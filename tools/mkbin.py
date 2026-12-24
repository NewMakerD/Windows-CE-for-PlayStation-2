#!/usr/bin/env python3
"""Pack an ELF into a Windows CE BIN image (B000FF format) or list a BIN file.

The layout matches what Platform Builder's makeimg writes as NK.BIN:
    "B000FF\\n", image start (u32), image length (u32),
    records of (address, length, checksum) followed by data,
    a final record with address 0 whose length field is the entry point.
The checksum is the 32-bit sum of the record's data bytes.
"""

import argparse
import struct
import sys

SIGNATURE = b"B000FF\n"
PT_LOAD = 1
DEFAULT_CHUNK = 0x10000


def read_elf(path):
    """Return (entry, [(address, data), ...]) for the loadable segments of an ELF."""
    with open(path, "rb") as handle:
        image = handle.read()

    if image[:4] != b"\x7fELF":
        raise SystemExit(f"{path}: not an ELF file")
    if image[5] != 1:
        raise SystemExit(f"{path}: expected a little-endian ELF")

    elf_class = image[4]
    if elf_class == 1:
        header = struct.unpack_from("<HHIIIIIHHHHHH", image, 16)
    elif elf_class == 2:
        header = struct.unpack_from("<HHIQQQIHHHHHH", image, 16)
    else:
        raise SystemExit(f"{path}: unknown ELF class {elf_class}")

    entry = header[3] & 0xFFFFFFFF
    program_header_offset = header[4]
    program_header_size = header[8]
    program_header_count = header[9]

    segments = []
    for index in range(program_header_count):
        offset = program_header_offset + index * program_header_size
        if elf_class == 1:
            fields = struct.unpack_from("<IIIIIIII", image, offset)
            p_type, p_offset, p_vaddr, p_filesz = fields[0], fields[1], fields[2], fields[4]
        else:
            fields = struct.unpack_from("<IIQQQQQQ", image, offset)
            p_type, p_offset, p_vaddr, p_filesz = fields[0], fields[2], fields[3], fields[5]
        if p_type == PT_LOAD and p_filesz > 0:
            segments.append((p_vaddr & 0xFFFFFFFF, image[p_offset:p_offset + p_filesz]))

    if not segments:
        raise SystemExit(f"{path}: no loadable segments")
    return entry, segments


def build_bin(entry, segments, chunk):
    """Return the BIN bytes plus (record count, start, end)."""
    records = []
    for address, data in segments:
        if not 0x80000000 <= address < 0xC0000000:
            raise SystemExit(f"segment at 0x{address:08X} is not in KSEG0/KSEG1")
        for offset in range(0, len(data), chunk):
            records.append((address + offset, data[offset:offset + chunk]))

    start = min(address for address, _ in records)
    end = max(address + len(data) for address, data in records)

    output = bytearray(SIGNATURE)
    output += struct.pack("<II", start, end - start)
    for address, data in records:
        output += struct.pack("<III", address, len(data), sum(data) & 0xFFFFFFFF)
        output += data
    output += struct.pack("<III", 0, entry, 0)
    return bytes(output), len(records), start, end


def dump_bin(path, limit):
    """List the records of a BIN image; return the number of bad records."""
    with open(path, "rb") as handle:
        image = handle.read()

    if image[:len(SIGNATURE)] != SIGNATURE:
        raise SystemExit(f"{path}: missing B000FF signature")

    start, length = struct.unpack_from("<II", image, 7)
    print(f"{path}: header image 0x{start:08X}-0x{start + length:08X} ({length} bytes)")

    position = len(SIGNATURE) + 8
    count = 0
    bad = 0
    while True:
        if position + 12 > len(image):
            raise SystemExit(f"{path}: truncated, no terminating record")
        address, size, checksum = struct.unpack_from("<III", image, position)
        position += 12
        if address == 0:
            print(f"  entry point 0x{size:08X}")
            break

        data = image[position:position + size]
        position += size
        ok = len(data) == size and (sum(data) & 0xFFFFFFFF) == checksum
        count += 1
        if not ok:
            bad += 1
        if count <= limit or not ok:
            status = "ok" if ok else "BAD"
            print(f"  record {count:5}: 0x{address:08X} +0x{size:06X}  checksum {status}")

    if count > limit:
        print(f"  ... {count - limit} more records not listed")
    print(f"  {count} records, {bad} bad")
    return bad


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)

    build = commands.add_parser("build", help="pack an ELF into a BIN image")
    build.add_argument("elf")
    build.add_argument("output")
    build.add_argument("--chunk", type=lambda text: int(text, 0), default=DEFAULT_CHUNK,
                       help="maximum record size in bytes (default 0x10000)")

    dump = commands.add_parser("dump", help="list the records of a BIN image")
    dump.add_argument("bin")
    dump.add_argument("--limit", type=int, default=40, help="records to list (default 40)")

    args = parser.parse_args()

    if args.command == "build":
        entry, segments = read_elf(args.elf)
        data, record_count, start, end = build_bin(entry, segments, args.chunk)
        with open(args.output, "wb") as handle:
            handle.write(data)
        print(f"{args.output}: {record_count} records, 0x{start:08X}-0x{end:08X}, entry 0x{entry:08X}")
        return 0

    return 1 if dump_bin(args.bin, args.limit) else 0


if __name__ == "__main__":
    sys.exit(main())
