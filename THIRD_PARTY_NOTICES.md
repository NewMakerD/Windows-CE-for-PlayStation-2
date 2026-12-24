# Third-party components

## In this repository

| Component | Where | License |
|---|---|---|
| ps2dev debug screen font | `bsp/PS2/KERNEL/HAL/oalfont.c` | Academic Free License 2.0 (ps2sdk) |
| Freedoom 0.13.0 door sound | `bsp/PS2/APPS/PS2TONE/door.inc` | BSD-3-Clause, see `docs/Freedoom-audio-license.txt` |

## Used to build, not in this repository

| Component | Used for | License |
|---|---|---|
| [ps2sdk](https://github.com/ps2dev/ps2sdk) and the ps2dev toolchain | `ceboot` and `iop/ps2snd`; `ceboot.elf` embeds the ps2sdk IOP modules iomanX, fileXio, bdm, bdmfs_fatfs, usbd_mini and usbmass_bd_mini | Academic Free License 2.0 (with the licenses of the parts ps2sdk includes) |
| Microsoft Windows CE 3.0 Platform Builder | the operating system: kernel, GWES, Explorer, Internet Explorer, the sysgen libraries, the build tools | Microsoft license; **not included and not redistributable** |
| Two GWES stubs from Platform Builder's CEPC sample platform (`battery.c`, `nleddrv.cpp`) | battery and notification LED stubs | Microsoft sample code; copied from your own Platform Builder install at build time (`tools/pb_build_guest.cmd`) |

An `NK.BIN` built from this repository contains Microsoft code. Do not
publish it; anyone who wants to run PS2CE builds the image with their own
licensed copy of Platform Builder 3.0.

## Tools used for testing

- [Iris](https://github.com/allkern/iris), a PlayStation 2 emulator with the
  EE MMU (TLB) emulation that Windows CE needs.
- PCSX2 (only up to the first TLB miss: it does not emulate the EE TLB).
