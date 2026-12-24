#!/usr/bin/env python3
"""
mkusbimg.py - a USB stick image for emulators: an MBR with one FAT32
partition holding PS2CE\\CEBOOT.ELF and PS2CE\\NK.BIN, as copy-to-usb.cmd
leaves them on a real stick. Iris plugs it in with
    iris.exe ... --usb1 msd --usb1-image out\\usb.img

The partition starts at 1 MB, clusters are one 512-byte sector (so that a
small image still has the 65525 clusters FAT32 needs); names are 8.3.

Usage:
    python3 tools/mkusbimg.py --elf out/ceboot.elf --nk out/ce/NK.BIN --out out/usb.img [--size-mb 64]
"""
import argparse
import struct
from pathlib import Path

SECTOR = 512
PARTITION_START = 2048              # 1 MB
RESERVED = 32
FATS = 2
ROOT_CLUSTER = 2
END_OF_CHAIN = 0x0FFFFFFF


def fat_geometry(partition_sectors):
    """(sectors per FAT, cluster count) for one sector per cluster."""
    fat_sectors = 1
    while True:
        data = partition_sectors - RESERVED - FATS * fat_sectors
        clusters = data
        needed = ((clusters + 2) * 4 + SECTOR - 1) // SECTOR
        if needed <= fat_sectors:
            return fat_sectors, clusters
        fat_sectors = needed


def entry(name, attributes, cluster, size):
    """A 32-byte short directory entry; the date is 15.06.2000 12:00."""
    date = ((2000 - 1980) << 9) | (6 << 5) | 15
    time = 12 << 11
    return struct.pack("<11sBBBHHHHHHHI", name, attributes, 0, 0, time, date, date,
                       cluster >> 16, time, date, cluster & 0xFFFF, size)


def short_name(name):
    base, _, extension = name.partition(".")
    return base.upper().ljust(8).encode("ascii") + extension.upper().ljust(3).encode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--elf", required=True)
    parser.add_argument("--nk", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--size-mb", type=int, default=64)
    parser.add_argument("--sound", help="sound module (default: PS2SND.IRX next to the loader, if present)")
    arguments = parser.parse_args()

    total = arguments.size_mb * 1024 * 1024 // SECTOR
    partition = total - PARTITION_START
    fat_sectors, clusters = fat_geometry(partition)
    if clusters < 65525:
        raise SystemExit("too small for FAT32: give --size-mb 40 or more")
    data_start = RESERVED + FATS * fat_sectors          # first data sector, in the partition

    files = [("CEBOOT.ELF", Path(arguments.elf).read_bytes()),
             ("NK.BIN", Path(arguments.nk).read_bytes())]
    sound_file = Path(arguments.sound) if arguments.sound else Path(arguments.elf).with_name("PS2SND.IRX")
    if arguments.sound or sound_file.is_file():
        files.append(("PS2SND.IRX", sound_file.read_bytes()))
        notice = Path(__file__).resolve().parent.parent / "docs" / "Freedoom-audio-license.txt"
        if notice.is_file():
            files.append(("FREEDOOM.TXT", notice.read_bytes()))
    fat = [0x0FFFFFF8, END_OF_CHAIN, END_OF_CHAIN]      # media, reserved, root directory
    folder_cluster = len(fat)
    fat.append(END_OF_CHAIN)                            # PS2CE folder: one cluster
    placements = []
    for name, data in files:
        count = max(1, (len(data) + SECTOR - 1) // SECTOR)
        first = len(fat)
        fat += list(range(first + 1, first + count)) + [END_OF_CHAIN]
        placements.append((name, data, first))
    if len(fat) - 2 > clusters:
        raise SystemExit("the files do not fit: give a larger --size-mb")

    image = bytearray(total * SECTOR)

    # MBR: one FAT32 (LBA) partition from 1 MB to the end.
    mbr = bytearray(SECTOR)
    mbr[446:462] = struct.pack("<B3sB3sII", 0x00, b"\xFE\xFF\xFF", 0x0C, b"\xFE\xFF\xFF",
                               PARTITION_START, partition)
    mbr[510:512] = b"\x55\xAA"
    image[0:SECTOR] = mbr

    base = PARTITION_START * SECTOR
    boot = bytearray(SECTOR)
    boot[0:3] = b"\xEB\x58\x90"
    boot[3:11] = b"MSWIN4.1"
    struct.pack_into("<HBHBHHBHHHII", boot, 11, SECTOR, 1, RESERVED, FATS, 0, 0, 0xF8, 0,
                     63, 255, PARTITION_START, partition)
    struct.pack_into("<IHHIHH", boot, 36, fat_sectors, 0, 0, ROOT_CLUSTER, 1, 6)
    struct.pack_into("<BBBI11s8s", boot, 64, 0x80, 0, 0x29, 0x50533243,
                     b"PS2CE      ", b"FAT32   ")
    boot[510:512] = b"\x55\xAA"
    info = bytearray(SECTOR)
    struct.pack_into("<I", info, 0, 0x41615252)
    struct.pack_into("<III", info, 484, 0x61417272, clusters - (len(fat) - 2), len(fat))
    struct.pack_into("<I", info, 508, 0xAA550000)
    for copy in (0, 6):                                  # boot sector and its backup
        image[base + copy * SECTOR:base + (copy + 1) * SECTOR] = boot
        image[base + (copy + 1) * SECTOR:base + (copy + 2) * SECTOR] = info

    table = b"".join(struct.pack("<I", value) for value in fat)
    for number in range(FATS):
        start = base + (RESERVED + number * fat_sectors) * SECTOR
        image[start:start + len(table)] = table

    def cluster_offset(cluster):
        return base + (data_start + cluster - 2) * SECTOR

    root = entry(b"PS2CE      ", 0x08, 0, 0) + entry(short_name("PS2CE"), 0x10, folder_cluster, 0)
    image[cluster_offset(ROOT_CLUSTER):cluster_offset(ROOT_CLUSTER) + len(root)] = root
    folder = entry(b".          ", 0x10, folder_cluster, 0) + entry(b"..         ", 0x10, 0, 0)
    for name, data, first in placements:
        folder += entry(short_name(name), 0x20, first, len(data))
        image[cluster_offset(first):cluster_offset(first) + len(data)] = data
    image[cluster_offset(folder_cluster):cluster_offset(folder_cluster) + len(folder)] = folder

    Path(arguments.out).write_bytes(bytes(image))
    print(f"{arguments.out}: {arguments.size_mb} MB, FAT32, {clusters} clusters; "
          + ", ".join(f"PS2CE\\{name} ({len(data)} bytes)" for name, data, _ in placements))


if __name__ == "__main__":
    main()
