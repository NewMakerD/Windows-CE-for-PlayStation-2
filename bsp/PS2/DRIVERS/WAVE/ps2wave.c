/* CE 3.0 wave output PDD. The Microsoft WAVEMDD owns the user buffers and
 * calls CONTINUE on its interrupt thread. This code never retains a pointer
 * to the caller's PCM; saved header identities are used only in the live list.
 * A header is returned to WAVEMDD only after the SPU double buffer drained.
 */
#include <windows.h>
#include <mmsystem.h>
#include <nkintr.h>
#include <pkfuncs.h>
#include <waveddsi.h>
#include "oalintr.h"
#include "ps2snd.h"

#define CHUNK 512
#define TARGET_QUEUE (5 * CHUNK * 4)
#define MAX_HEADERS 32
#define P_IDLE 0
#define P_RUN 1
#define P_PAUSED 2
#define P_END 3

DWORD gIntrAudio = SYSINTR_PS2_AUDIO;
static CRITICAL_SECTION lock;
static BOOL lock_ready, opened;
static DWORD run_state, gain = 0xFFFFFFFF;
static DWORD rate, channels, bits, frame_size;
static short dest_pcm[CHUNK * 2];

typedef struct {
    DWORD phase;
    int prev_l, prev_r;
    BOOL primed;
} PHASE;
static PHASE converter;

typedef struct {
    PWAVEHDR id;
    DWORD used, endpoint, observed_block;
    BOOL submitted, observed;
} HEADER_CURSOR;
static HEADER_CURSOR pending[MAX_HEADERS];

static BOOL control(DWORD cmd, DWORD value)
{
    PS2SND_CONTROL req;
    req.dwCommand = cmd;
    req.dwValue = value;
    return KernelIoControl(IOCTL_HAL_PS2_SND_CONTROL, &req, sizeof(req), NULL, 0, NULL);
}

static BOOL info(PS2SND_INFO *s)
{
    DWORD actual = 0;
    return KernelIoControl(IOCTL_HAL_PS2_SND_INFO, NULL, 0, s, sizeof(*s), &actual)
        && actual == sizeof(*s) && (s->dwFlags & PS2SND_INFO_AVAILABLE) != 0;
}

static DWORD send_pcm(const short *samples, DWORD frames)
{
    DWORD accepted = 0, actual = 0;
    if (!KernelIoControl(IOCTL_HAL_PS2_SND_WRITE, (LPVOID)samples, frames * 4,
                         &accepted, sizeof(accepted), &actual) || actual != sizeof(accepted))
        return 0;
    return accepted <= frames * 4 ? accepted / 4 : 0;
}

static int sample(const BYTE *p)
{
    unsigned int val;
    if (bits == 8)
        return ((int)*p - 128) * 256;
    val = (unsigned int)p[0] | ((unsigned int)p[1] << 8);
    return val < 32768 ? (int)val : (int)val - 65536;
}

/* Integer interpolation with a rational phase: no sampling-rate drift and
 * the same waveform whatever the input header boundaries. */
static DWORD render(const BYTE *p, DWORD in_frames, PHASE *phase, DWORD limit, DWORD *used)
{
    DWORD n = 0, i = 0, f;
    int l, r, a, b;
    while (i < in_frames && n < limit) {
        l = sample(p);
        r = channels == 2 ? sample(p + bits / 8) : l;
        if (!phase->primed) {
            phase->prev_l = l;
            phase->prev_r = r;
            phase->primed = TRUE;
        }
        f = phase->phase * 256 / PS2SND_OUT_RATE;
        a = phase->prev_l + (l - phase->prev_l) * (int)f / 256;
        b = phase->prev_r + (r - phase->prev_r) * (int)f / 256;
        dest_pcm[n * 2] = (short)(a * (int)(gain & 65535) / 65535);
        dest_pcm[n * 2 + 1] = (short)(b * (int)(gain >> 16) / 65535);
        n++;
        phase->phase += rate;
        if (phase->phase >= PS2SND_OUT_RATE) {
            phase->phase -= PS2SND_OUT_RATE;
            phase->prev_l = l;
            phase->prev_r = r;
            p += frame_size;
            i++;
        }
    }
    *used = i;
    return n;
}

static HEADER_CURSOR *cursor(PWAVEHDR item)
{
    unsigned int i;
    HEADER_CURSOR *free_slot = NULL;
    for (i = 0; i < MAX_HEADERS; i++) {
        if (pending[i].id == item)
            return &pending[i];
        if (!pending[i].id && !free_slot)
            free_slot = &pending[i];
    }
    if (free_slot) {
        memset(free_slot, 0, sizeof(*free_slot));
        free_slot->id = item;
    }
    return free_slot;
}

static void pump(PWAVEHDR head)
{
    PS2SND_INFO state;
    HEADER_CURSOR *h;
    PHASE tmp;
    DWORD written, budget, available, consumed, frames, sent, limit, pad;
    static const short silence[8] = {0};
    if (!info(&state) || !frame_size)
        return;
    written = state.dwWritten;
    budget = state.dwQueued < TARGET_QUEUE ? TARGET_QUEUE - state.dwQueued : 0;
    if (budget > state.dwFree)
        budget = state.dwFree;
    for (; head; head = head->lpNext) {
        if (!head->dwBufferLength || head->dwBytesRecorded == head->dwBufferLength) {
            if (head->dwFlags & WHDR_ENDLOOP)
                break;
            continue;
        }
        h = cursor(head);
        if (!h)
            break;
        while (!h->submitted) {
            available = (head->dwBufferLength - h->used) / frame_size;
            if (!available) {
                /* If no more data is linked, push a partial DMA quadword out.
                 * Never strand even a one-frame final header in the EE. */
                if (!head->lpNext || (head->dwFlags & WHDR_ENDLOOP)) {
                    pad = ((0u - written) & 15) / 4;
                    if (pad) {
                        if (budget / 4 < pad || send_pcm(silence, pad) != pad)
                            return;
                        budget -= pad * 4;
                        written += pad * 4;
                    }
                }
                h->endpoint = written;
                h->submitted = TRUE;
                break;
            }
            limit = budget / 4;
            if (limit > CHUNK)
                limit = CHUNK;
            if (!limit)
                return;
            tmp = converter;
            frames = render((const BYTE *)head->lpData + h->used, available, &tmp, limit, &consumed);
            sent = send_pcm(dest_pcm, frames);
            if (!sent)
                return;
            if (sent != frames) {
                tmp = converter;
                render((const BYTE *)head->lpData + h->used, available, &tmp, sent, &consumed);
            }
            converter = tmp;
            h->used += consumed * frame_size;
            written += sent * 4;
            budget -= sent * 4;
        }
        /* IOP's read_count means copied to an SPU half, not yet audible. */
        if ((LONG)(state.dwPlayed - h->endpoint) >= 0) {
            if (!h->observed) {
                h->observed = TRUE;
                h->observed_block = state.dwBlocks;
            } else if (state.dwBlocks - h->observed_block >= 2) {
                head->dwBytesRecorded = head->dwBufferLength;
                h->id = NULL;
            }
        }
        if (head->dwFlags & WHDR_ENDLOOP)
            break;
    }
}

static void reset_stream(void)
{
    control(PS2SND_CMD_IRQ_OFF, 0);
    control(PS2SND_CMD_FLUSH, 0);
    memset(&converter, 0, sizeof(converter));
    memset(pending, 0, sizeof(pending));
    run_state = P_IDLE;
}

BOOL PDD_AudioInitialize(DWORD index)
{
    PS2SND_INFO s;
    (void)index;
    if (!info(&s)) {
        RETAILMSG(1, (TEXT("ps2wave: no ready SPU2 endpoint; driver not loaded\r\n")));
        return FALSE;
    }
    InitializeCriticalSection(&lock);
    lock_ready = TRUE;
    RETAILMSG(1, (TEXT("ps2wave: CE waveOut ready, %u Hz stereo, ring %u\r\n"), s.dwRate, s.dwRingSize));
    return TRUE;
}

VOID PDD_AudioDeinitialize(void)
{
    if (lock_ready) {
        reset_stream();
        opened = FALSE;
        lock_ready = FALSE;
        DeleteCriticalSection(&lock);
    }
}

VOID PDD_AudioPowerHandler(BOOL down)
{
    if (down) {
        control(PS2SND_CMD_IRQ_OFF, 0);
        run_state = P_IDLE;
    }
}

DWORD PDD_AudioMessage(UINT msg, DWORD p1, DWORD p2)
{
    return MMSYSERR_NOTSUPPORTED;
}

AUDIO_STATE PDD_AudioGetInterruptType(void)
{
    AUDIO_STATE value = AUDIO_STATE_IGNORE;
    if (!lock_ready)
        return value;
    EnterCriticalSection(&lock);
    if (run_state == P_RUN)
        value = AUDIO_STATE_OUT_PLAYING;
    else if (run_state == P_END)
        value = AUDIO_STATE_OUT_STOPPED;
    LeaveCriticalSection(&lock);
    return value;
}

static MMRESULT wave_message(DWORD code, DWORD p1, DWORD p2)
{
    WAVEOUTCAPS caps;
    const WAVEFORMATEX *fmt;
    switch (code) {
    case WPDM_GETDEVCAPS:
        if (!p1)
            return MMSYSERR_NOERROR; /* MDD device-count query */
        memset(&caps, 0, sizeof(caps));
        caps.vDriverVersion = 0x0100;
        memcpy(caps.szPname, TEXT("PS2 SPU2 stereo"), sizeof(TEXT("PS2 SPU2 stereo")));
        caps.wChannels = 2;
        caps.dwFormats = WAVE_FORMAT_1M08 | WAVE_FORMAT_1M16 | WAVE_FORMAT_1S08 | WAVE_FORMAT_1S16 |
                         WAVE_FORMAT_2M08 | WAVE_FORMAT_2M16 | WAVE_FORMAT_2S08 | WAVE_FORMAT_2S16 |
                         WAVE_FORMAT_4M08 | WAVE_FORMAT_4M16 | WAVE_FORMAT_4S08 | WAVE_FORMAT_4S16;
        caps.dwSupport = WAVECAPS_VOLUME | WAVECAPS_LRVOLUME;
        memcpy((void *)p1, &caps, p2 < sizeof(caps) ? p2 : sizeof(caps));
        return MMSYSERR_NOERROR;
    case WPDM_OPEN:
        fmt = (const WAVEFORMATEX *)p1;
        if (!fmt || fmt->wFormatTag != WAVE_FORMAT_PCM || fmt->nChannels < 1 || fmt->nChannels > 2 ||
            (fmt->wBitsPerSample != 8 && fmt->wBitsPerSample != 16) || fmt->nSamplesPerSec < 8000 ||
            fmt->nSamplesPerSec > 48000 || fmt->nBlockAlign != fmt->nChannels * fmt->wBitsPerSample / 8)
            return WAVERR_BADFORMAT;
        if (p2)
            return MMSYSERR_NOERROR;
        if (opened)
            return MMSYSERR_ALLOCATED;
        rate = fmt->nSamplesPerSec;
        channels = fmt->nChannels;
        bits = fmt->wBitsPerSample;
        frame_size = fmt->nBlockAlign;
        reset_stream();
        opened = TRUE;
        return MMSYSERR_NOERROR;
    case WPDM_START:
    case WPDM_RESTART:
        if (!opened)
            return MMSYSERR_INVALHANDLE;
        /* Prime the ring before releasing SPU2, including a stream restarted after pause. */
        control(PS2SND_CMD_PAUSE, 0);
        run_state = P_RUN;
        pump((PWAVEHDR)p1);
        control(PS2SND_CMD_RESUME, 0);
        control(PS2SND_CMD_IRQ_ON, 8);
        return MMSYSERR_NOERROR;
    case WPDM_CONTINUE:
        if (run_state == P_RUN)
            pump((PWAVEHDR)p1);
        return MMSYSERR_NOERROR;
    case WPDM_ENDOFDATA:
        run_state = P_END;
        return MMSYSERR_NOERROR;
    case WPDM_STANDBY:
        if (run_state == P_END) {
            control(PS2SND_CMD_IRQ_OFF, 0);
            run_state = P_IDLE;
        }
        return MMSYSERR_NOERROR;
    case WPDM_PAUSE:
        control(PS2SND_CMD_PAUSE, 0);
        control(PS2SND_CMD_IRQ_OFF, 0);
        run_state = P_PAUSED;
        return MMSYSERR_NOERROR;
    case WPDM_STOP:
        reset_stream();
        return MMSYSERR_NOERROR;
    case WPDM_CLOSE:
        reset_stream();
        opened = FALSE;
        return MMSYSERR_NOERROR;
    case WPDM_SETVOLUME:
        gain = p1;
        return MMSYSERR_NOERROR;
    case WPDM_GETVOLUME:
        if (!p1)
            return MMSYSERR_INVALPARAM;
        *(DWORD *)p1 = gain;
        return MMSYSERR_NOERROR;
    default:
        return MMSYSERR_NOTSUPPORTED;
    }
}

MMRESULT PDD_WaveProc(WAPI_INOUT dir, DWORD code, DWORD p1, DWORD p2)
{
    MMRESULT result;
    if (dir != WAPI_OUT || !lock_ready)
        return MMSYSERR_NOTSUPPORTED;
    EnterCriticalSection(&lock);
    result = wave_message(code, p1, p2);
    LeaveCriticalSection(&lock);
    return result;
}
