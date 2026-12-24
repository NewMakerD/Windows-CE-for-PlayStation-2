<h1 align="center">Windows CE for PlayStation 2</h1>

<p align="center">
  <b>Windows CE 3.0 running natively on the PlayStation 2 — on a real console.</b><br>
  No emulation layer: the Emotion Engine runs the Windows CE kernel itself.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-PlayStation%202-003791" alt="Platform: PlayStation 2">
  <img src="https://img.shields.io/badge/OS-Windows%20CE%203.0-0078D6" alt="OS: Windows CE 3.0">
  <img src="https://img.shields.io/badge/CPU-MIPS%20R5900-555555" alt="CPU: MIPS R5900">
  <img src="https://img.shields.io/badge/real%20hardware-SCPH--90008-2ea44f" alt="Runs on a real SCPH-90008">
  <img src="https://img.shields.io/badge/license-MIT-blue" alt="License: MIT">
</p>

<p align="center">
  <img src="docs/iris-desktop.png" width="640" alt="Windows CE 3.0 desktop on the PlayStation 2">
</p>

<p align="center"><a href="README.ru.md">Русская версия</a> · <a href="docs/BUILD.ru.md">Build guide</a> · <a href="docs/STORY.ru.md">The story</a></p>

---

## What works

| | |
|---|---|
| ✅ | Explorer desktop, Start menu, Internet Explorer (offline) |
| ✅ | DualShock 2 as mouse and keyboard, on-screen keyboard |
| ✅ | Sound through the SPU2 (`waveOut`, 48 kHz stereo) |
| ✅ | 640×512 PAL / 640×448 NTSC, 16-bit colour |
| ✅ | Kernel text console on the TV, crash reports |
| ✅ | Boot from a USB stick, CD-R / DVD-R (modchip), memory card |
| ✅ | **Tested on a real SCPH-90008** (USB stick, uLaunchELF) and in the Iris emulator |
| 🚧 | Network, USB devices inside Windows CE |
| 🚧 | Windows CE .NET 4.2 port: boots on the console, sound still silent (not in this repository yet) |

## Screenshots

<table>
  <tr>
    <td align="center"><img src="docs/iris-pad-startmenu.png" width="280"><br>Start menu</td>
    <td align="center"><img src="docs/iris-pad-mycomputer.png" width="280"><br>My Computer</td>
    <td align="center"><img src="docs/iris-pad-keyboard.png" width="280"><br>On-screen keyboard (L3)</td>
  </tr>
  <tr>
    <td align="center"><img src="docs/iris-cop0-explorer.png" width="280"><br>Explorer</td>
    <td align="center"><img src="docs/iris-cop0-cmd.png" width="280"><br>Command Prompt</td>
    <td align="center"><img src="docs/iris-debug-console.png" width="280"><br>Kernel console (L3+R3)</td>
  </tr>
</table>

## Controls

| Button | Action |
|---|---|
| Left stick | pointer |
| × / ○ | left / right mouse button |
| □ / △ | Enter / Esc |
| START | Start menu |
| SELECT | Alt+Tab |
| L1 / R1 · L2 / R2 | Shift+Tab / Tab · Page Up / Page Down |
| D-pad | arrow keys |
| L3 | on-screen keyboard |
| L3+R3 | kernel console ↔ desktop |

While the loader runs, hold **△** to start without sound or **SELECT** to keep the console on the TV.

## Try it

> **This repository contains no Microsoft code or binaries.** The Windows CE image (`NK.BIN`)
> is built with your own copy of Microsoft Windows CE 3.0 Platform Builder and contains
> Microsoft code, so it is not distributed here.

1. **Build** the image: step-by-step guide from an empty PC (in Russian for now) —
   [`docs/BUILD.ru.md`](docs/BUILD.ru.md). In short: a Windows 2000 VM with Platform Builder 3.0,
   the ps2dev toolchain in WSL, then `build.cmd` and `pb-build.cmd full`.
2. **Run on a PS2**: `copy-to-usb.cmd E:` and start `mass:/PS2CE/ceboot.elf` from uLaunchELF,
   or burn `PS2CE.bin`/`.cue` (CD-R) or `PS2CE.iso` (DVD-R) for a modchip.
3. **Or run in [Iris](https://github.com/allkern/iris)**: `run-iris.cmd` with your own BIOS dump.
   PCSX2 does not emulate the EE TLB and cannot run it.

## How it works

<details>
<summary>The short version</summary>

- **`ceboot/`** — the loader (ps2sdk). It finds `NK.BIN` next to itself, on `cdrom0:`, `mc0:`,
  `mass:` or `host:`, loads the Platform Builder BIN records into RAM, starts the controller and
  sound modules on the IOP and jumps into the kernel.
- **The IOP keeps working for Windows CE**, which has no SIF RPC: PADMAN writes the controller
  state into EE RAM by DMA, and the `iop/ps2snd` module plays a PCM ring through SPU2 core 1
  and reports its state the same way. The kernel only reads and writes memory.
- **`bsp/PS2/`** — the board support package for Platform Builder 3.0. The image is built from
  the MIPS **R4100** library set; the OAL adapts the kernel to the R5900 at boot (TLB page frame
  units and PageMask, the R5900 interrupt vector, cache operations, the EE timer as the 1 ms
  tick) and drives the GS, the controller and the sound ring. Drivers: `ddi_ps2.dll` (display),
  `ps2wave.dll` (sound), `ps2pad.exe` (controller as mouse and keyboard).
- **`tools/r5900fix.py`** rewrites every loop the R5900 short-loop erratum can hit and puts the
  `sync.p` the R5900 needs after COP0 writes into the kernel; `tools/r5900verify.py` checks that
  the finished `NK.BIN` really contains the patched modules. An emulator would never notice
  the difference — a real console does.

The full development log (in Russian): [`docs/DEVELOPMENT.ru.md`](docs/DEVELOPMENT.ru.md).
</details>

## Credits

- [ps2dev / ps2sdk](https://github.com/ps2dev/ps2sdk) — toolchain, loader libraries, IOP modules,
  the console font.
- [Iris](https://github.com/allkern/iris) — the emulator that made this possible before the first
  run on hardware.
- [Freedoom](https://freedoom.github.io/) — the door sound of the audio test.

Windows, Windows CE and Platform Builder are trademarks of Microsoft Corporation. PlayStation is a
trademark of Sony Interactive Entertainment. This project is not affiliated with either.

## License

The PS2CE code is under the [MIT License](LICENSE). Third-party parts keep their licenses:
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
