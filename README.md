# PS2CE — Windows CE 3.0 on the PlayStation 2

*Русская версия: [README.ru.md](README.ru.md)*

Windows CE 3.0 running natively on the PlayStation 2's Emotion Engine (MIPS R5900),
without emulation: the Explorer desktop, Internet Explorer, the DualShock 2 as mouse and
keyboard, an on-screen keyboard and sound through the SPU2.

It boots on a real **SCPH-90008** (PAL slim, modchip) from a USB stick through
uLaunchELF, and in the [Iris](https://github.com/allkern/iris) emulator.

![Windows CE 3.0 desktop on the PlayStation 2 (Iris)](docs/iris-desktop.png)

| Start menu | My Computer | Kernel console (L3+R3) |
|---|---|---|
| ![Start menu](docs/iris-pad-startmenu.png) | ![My Computer](docs/iris-pad-mycomputer.png) | ![Kernel console](docs/iris-debug-console.png) |

> **This repository contains no Microsoft code or binaries.** It is the PS2 port: the
> loader, the board support package (OAL and drivers), the IOP sound module and the
> tools. To build the operating system image you need your own licensed copy of
> Microsoft Windows CE 3.0 Platform Builder. The resulting `NK.BIN` contains Microsoft
> code: please do not publish it.

## Status

| What | State |
|---|---|
| Kernel, scheduler, processes, memory (R5900 MMU with the R4100 kernel) | works |
| Display: 640×512 PAL / 640×448 NTSC, 16-bit, GS upload | works |
| GWES, Explorer desktop, Internet Explorer (offline) | works |
| DualShock 2 as mouse and keyboard, on-screen keyboard | works |
| Sound: `waveOut` through SPU2 (own IOP module), 48 kHz stereo | works |
| Kernel text console on the TV, crash reports | works |
| Boot from USB stick, CD-R / DVD-R (modchip), memory card, `host:` | works (USB tested on hardware) |
| R5900 short-loop erratum and COP0 hazards (binary patching) | done |
| Real hardware: SCPH-90008 | desktop, controller and sound work |
| Network, USB devices in Windows CE, memory card file system | not yet |

A Windows CE .NET 4.2 port also boots on the console (sound still silent there); it is not
part of this repository yet.

## How it works

- **`ceboot/`** — the loader, built with ps2sdk. It finds `NK.BIN` (next to itself, on
  `cdrom0:`, `mc0:`, `mass:` or `host:`), loads the Platform Builder BIN records into RAM,
  starts `rom0:PADMAN` and the sound module on the IOP and jumps into the kernel.
- **The IOP keeps working for Windows CE**, which has no SIF RPC: PADMAN writes the
  controller state into EE RAM by DMA, and `iop/ps2snd` plays a PCM ring through SPU2
  core 1 and reports its state the same way. The kernel only reads and writes memory.
- **`bsp/PS2/`** — the board support package for Platform Builder 3.0. The images are built
  with the MIPS **R4100** library set (software floating point, 4 KB pages); the OAL adapts
  the kernel to the R5900 at boot (page frame units and PageMask of the TLB, the R5900
  interrupt vector, cache operations, the EE timer as the 1 ms tick) and drives the GS
  (RGB565 frame converted to PSMCT16 and sent over GIF DMA), the controller and the sound
  ring. Drivers: `ddi_ps2.dll` (GPE display driver), `ps2wave.dll` (WAVEMDD PDD),
  `ps2pad.exe` (controller as mouse and keyboard).
- **`tools/r5900fix.py`** rewrites, before `makeimg`, every loop the R5900 short-loop
  erratum can hit and puts the `sync.p` the R5900 needs after COP0 writes into the kernel.
  `tools/r5900verify.py` checks that the finished `NK.BIN` really contains the patched
  modules (an emulator would not notice the difference, a console does).

The full development log, in Russian, with every problem and how it was solved:
[`docs/DEVELOPMENT.ru.md`](docs/DEVELOPMENT.ru.md) and the story
[`docs/STORY.ru.md`](docs/STORY.ru.md).

## Controls

| Button | Action |
|---|---|
| Left stick (D-pad in digital mode) | pointer |
| × / ○ | left / right mouse button |
| □ / △ | Enter / Esc |
| START | Start menu |
| SELECT | Alt+Tab |
| L1 / R1, L2 / R2 | Shift+Tab / Tab, Page Up / Page Down |
| D-pad (analog mode) | arrow keys |
| L3 | on-screen keyboard |
| L3+R3 | kernel text console ↔ desktop |

While the loader runs: hold **△** to start without sound, hold **SELECT** to keep the
text console on the TV.

## Building

Step-by-step guide from scratch (in Russian for now): [`docs/BUILD.ru.md`](docs/BUILD.ru.md). In short, you need:

- a Windows 2000 virtual machine (VMware Workstation, `vmrun`) with **Platform Builder 3.0**
  and its MIPS R4100 libraries installed in `C:\WINCE300`;
- the **ps2dev toolchain and ps2sdk** (the scripts use WSL Ubuntu with `~/.ps2dev-env.sh`);
- **Python 3**.

```
build.cmd                  rem ceboot.elf and PS2SND.IRX into out\
pb-build.cmd full          rem the IESAMPLE image in the VM -> out\ce\NK.BIN, PS2CE.iso, PS2CE.bin/.cue
```

`pb-build.cmd` copies `bsp\PS2` into the VM as `C:\WINCE300\PLATFORM\PS2`, takes the two
GWES stubs (`battery.c`, `nleddrv.cpp`) from Platform Builder's own CEPC sample, builds
the image, patches the modules for the R5900, rebuilds the image from them and checks it
with `r5900verify.py` (report: `out\ce\r5900verify.txt`). `pb-build.cmd quick` rebuilds
only the platform; `MINKERN` instead of the default `IESAMPLE` builds a kernel-only image.

## Running

**Real PS2 (USB):** a FAT32 stick with an MBR partition table, then

```
copy-to-usb.cmd E:         rem E:\PS2CE\ceboot.elf, NK.BIN, PS2SND.IRX
```

and start `mass:/PS2CE/ceboot.elf` from uLaunchELF / wLaunchELF. Loading 10 MB over
USB 1.1 takes 10–20 seconds.

**Real PS2 (disc, modchip):** burn `out\ce\PS2CE.bin`/`.cue` to a CD-R (Mode 2) or
`out\ce\PS2CE.iso` to a DVD-R.

**Iris emulator:** `run-iris.cmd` (`host`, `disc`, `cd` or `usb`); set `IRIS` and `PS2_BIOS`
to your emulator and your own BIOS dump. PCSX2 does not emulate the EE TLB and stops at
the first TLB miss.

## Credits

- [ps2dev / ps2sdk](https://github.com/ps2dev/ps2sdk) — toolchain, loader libraries, IOP
  modules, the debug font.
- [Iris](https://github.com/allkern/iris) — the emulator that made this possible before
  the first run on hardware.
- [Freedoom](https://freedoom.github.io/) — the door sound of the audio test.
- Developed with the help of an AI assistant.

Windows, Windows CE and Platform Builder are trademarks of Microsoft Corporation.
PlayStation is a trademark of Sony Interactive Entertainment. This project is not affiliated
with either.

## License

The PS2CE code is under the [MIT License](LICENSE). Third-party parts keep their licenses:
see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
