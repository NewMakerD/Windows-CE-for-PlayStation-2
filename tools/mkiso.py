#!/usr/bin/env python3
"""
mkiso.py - a boot disc for a PS2 with a modchip: ceboot and NK.BIN on an
ISO 9660 image the PS2 BIOS starts through SYSTEM.CNF.

    SYSTEM.CNF   BOOT2 = cdrom0:\\CEBOOT.ELF;1, VER = 1.00, VMODE = PAL/NTSC
    CEBOOT.ELF   the loader (out/ceboot.elf); it opens cdrom0:\\NK.BIN;1
    NK.BIN       the Windows CE image (out/ce/NK.BIN)

Two images of the same file system:
  --iso  2048-byte sectors: for a DVD-R and for emulators (Iris -i, PCSX2);
  --bin  CD-ROM XA Mode 2 Form 1, 2352-byte sectors with sync, header,
         subheader, EDC and ECC, plus a .cue next to it: for a CD-R (PS2
         CDs are Mode 2; a Mode 1 CD-R is not read).
The system identifier is PLAYSTATION; directory records carry the CD-XA
attributes, the volume descriptor CD-XA001. The system area (sectors 0-15,
the logo of licensed discs) stays empty - a modchip boots the disc without it.

Usage:
    python3 tools/mkiso.py --elf out/ceboot.elf --nk out/ce/NK.BIN \\
        --iso out/PS2CE.iso --bin out/PS2CE.bin [--vmode PAL|NTSC]
"""
import argparse
import datetime
import struct
from pathlib import Path

SECTOR = 2048
RAW_SECTOR = 2352
PVD_SECTOR = 16
PADDING_SECTORS = 150           # two seconds of empty sectors at the end (lead-out margin)

XA_FILE = 0x0D55                # CD-XA attributes: owner/group/world read, Form 1 file
XA_DIRECTORY = 0x8D55

SUBMODE_DATA = 0x08
SUBMODE_EOR = 0x01
SUBMODE_EOF = 0x80


def both16(value):
    return struct.pack("<H", value) + struct.pack(">H", value)


def both32(value):
    return struct.pack("<I", value) + struct.pack(">I", value)


def padded(text, size):
    data = text.encode("ascii")
    if len(data) > size:
        raise ValueError(f"{text!r} is longer than {size}")
    return data + b" " * (size - len(data))


def long_date(moment):
    """17-byte volume descriptor date: digits and a GMT offset of 0."""
    return moment.strftime("%Y%m%d%H%M%S").encode("ascii") + b"00" + b"\0"


def short_date(moment):
    """7-byte directory record date."""
    return bytes([moment.year - 1900, moment.month, moment.day,
                  moment.hour, moment.minute, moment.second, 0])


def directory_record(name, extent, size, is_directory, moment):
    """One directory record with the 14-byte CD-XA system use field."""
    identifier = name
    record = bytearray()
    record += bytes([0, 0])                          # length (later), extended attribute length
    record += both32(extent) + both32(size)
    record += short_date(moment)
    record += bytes([0x02 if is_directory else 0x00, 0, 0])
    record += both16(1)                              # volume sequence number
    record += bytes([len(identifier)]) + identifier
    if len(identifier) % 2 == 0:
        record += b"\0"                              # the record starts on an even byte
    record += struct.pack(">HHH", 0, 0, XA_DIRECTORY if is_directory else XA_FILE)
    record += b"XA" + bytes([0]) + bytes(5)
    record[0] = len(record)
    return bytes(record)


def sectors_for(size):
    return max(1, (size + SECTOR - 1) // SECTOR)


class Layout:
    """The image as a list of 2048-byte sectors with their CD-XA submodes."""

    def __init__(self, files, moment):
        self.moment = moment
        # Sectors: 0-15 system area, 16 PVD, 17 terminator, 18 L path table,
        # 19 M path table, 20 root directory, files after it.
        self.root_sector = 20
        next_sector = self.root_sector + 1
        self.files = []
        for name, data in files:                     # SYSTEM.CNF first, then the rest
            self.files.append((name, data, next_sector))
            next_sector += sectors_for(len(data))
        self.total = next_sector + PADDING_SECTORS

    def root_directory(self):
        records = [directory_record(b"\0", self.root_sector, SECTOR, True, self.moment),
                   directory_record(b"\1", self.root_sector, SECTOR, True, self.moment)]
        for name, data, sector in sorted(self.files, key=lambda item: item[0]):
            records.append(directory_record(name.encode("ascii") + b";1", sector,
                                            len(data), False, self.moment))
        block = b"".join(records)
        if len(block) > SECTOR:
            raise ValueError("the root directory does not fit in one sector")
        return block + bytes(SECTOR - len(block))

    def path_table(self, big_endian):
        number = ">I" if big_endian else "<I"
        parent = ">H" if big_endian else "<H"
        entry = bytes([1, 0]) + struct.pack(number, self.root_sector) + struct.pack(parent, 1) + b"\0\0"
        return entry

    def primary_volume_descriptor(self):
        moment = self.moment
        table_size = len(self.path_table(False))         # 8 + identifier + its padding byte
        pvd = bytearray(SECTOR)
        pvd[0] = 1
        pvd[1:6] = b"CD001"
        pvd[6] = 1
        pvd[8:40] = padded("PLAYSTATION", 32)
        pvd[40:72] = padded("PS2CE", 32)
        pvd[80:88] = both32(self.total)
        pvd[120:124] = both16(1)
        pvd[124:128] = both16(1)
        pvd[128:132] = both16(SECTOR)
        pvd[132:140] = both32(table_size)
        pvd[140:144] = struct.pack("<I", 18)
        pvd[148:152] = struct.pack(">I", 19)
        root = directory_record(b"\0", self.root_sector, SECTOR, True, moment)[:34]
        root = bytes([34]) + root[1:]
        pvd[156:190] = root
        pvd[190:318] = padded("PS2CE", 128)
        pvd[318:446] = padded("PS2CE", 128)
        pvd[446:574] = padded("PS2CE TOOLS/MKISO.PY", 128)
        pvd[574:702] = padded("PLAYSTATION", 128)
        pvd[702:813] = b" " * 111
        pvd[813:830] = long_date(moment)
        pvd[830:847] = long_date(moment)
        pvd[847:864] = b"0" * 16 + b"\0"
        pvd[864:881] = long_date(moment)
        pvd[881] = 1
        pvd[1024:1032] = b"CD-XA001"
        return bytes(pvd)

    def sectors(self):
        """(user data, submode) for every sector of the image."""
        for _ in range(PVD_SECTOR):
            yield bytes(SECTOR), SUBMODE_DATA
        yield self.primary_volume_descriptor(), SUBMODE_DATA | SUBMODE_EOR
        terminator = bytearray(SECTOR)
        terminator[0] = 255
        terminator[1:6] = b"CD001"
        terminator[6] = 1
        yield bytes(terminator), SUBMODE_DATA | SUBMODE_EOR | SUBMODE_EOF
        for big_endian in (False, True):
            table = self.path_table(big_endian)
            yield table + bytes(SECTOR - len(table)), SUBMODE_DATA | SUBMODE_EOR | SUBMODE_EOF
        yield self.root_directory(), SUBMODE_DATA | SUBMODE_EOR | SUBMODE_EOF
        for name, data, sector in self.files:
            count = sectors_for(len(data))
            for index in range(count):
                chunk = data[index * SECTOR:(index + 1) * SECTOR]
                submode = SUBMODE_DATA
                if index == count - 1:
                    submode |= SUBMODE_EOR | SUBMODE_EOF
                yield chunk + bytes(SECTOR - len(chunk)), submode
        for _ in range(PADDING_SECTORS):
            yield bytes(SECTOR), SUBMODE_DATA


# --- CD-ROM Mode 2 Form 1 sectors: EDC (CRC32 0xD8018001) and ECC P/Q --------

def _tables():
    ecc_f = [0] * 256
    ecc_b = [0] * 256
    edc = [0] * 256
    for i in range(256):
        j = ((i << 1) ^ (0x11D if i & 0x80 else 0)) & 0xFF
        ecc_f[i] = j
        ecc_b[i ^ j] = i
        crc = i
        for _ in range(8):
            crc = (crc >> 1) ^ (0xD8018001 if crc & 1 else 0)
        edc[i] = crc
    return ecc_f, ecc_b, edc


ECC_F, ECC_B, EDC_TABLE = _tables()


def edc_of(data):
    crc = 0
    table = EDC_TABLE
    for byte in data:
        crc = (crc >> 8) ^ table[(crc ^ byte) & 0xFF]
    return crc


def ecc_block(source, major_count, minor_count, major_mult, minor_inc):
    """ECC P (86, 24, 2, 86) or Q (52, 43, 86, 88) over source = the sector
    from its header on (header zeroed for Mode 2)."""
    size = major_count * minor_count
    out = bytearray(2 * major_count)
    ecc_f = ECC_F
    for major in range(major_count):
        index = (major >> 1) * major_mult + (major & 1)
        ecc_a = 0
        ecc_b = 0
        for _ in range(minor_count):
            value = source[index]
            index += minor_inc
            if index >= size:
                index -= size
            ecc_a ^= value
            ecc_b ^= value
            ecc_a = ecc_f[ecc_a]
        ecc_a = ECC_B[ECC_F[ecc_a] ^ ecc_b]
        out[major] = ecc_a
        out[major + major_count] = ecc_a ^ ecc_b
    return out


def bcd(value):
    return ((value // 10) << 4) | (value % 10)


def raw_sector(lba, data, submode):
    """A 2352-byte Mode 2 Form 1 sector at logical block lba."""
    sector = bytearray(RAW_SECTOR)
    sector[0:12] = b"\x00" + b"\xFF" * 10 + b"\x00"
    subheader = bytes([0, 0, submode, 0])
    sector[16:24] = subheader + subheader
    sector[24:24 + SECTOR] = data
    struct.pack_into("<I", sector, 0x818, edc_of(sector[16:0x818]))
    # ECC with the header zeroed, as Mode 2 Form 1 asks.
    body = bytearray(sector[12:])
    body[0:4] = bytes(4)
    p = ecc_block(body, 86, 24, 2, 86)
    body[0x81C - 12:0x81C - 12 + 172] = p
    q = ecc_block(body, 52, 43, 86, 88)
    sector[0x81C:0x81C + 172] = p
    sector[0x8C8:0x8C8 + 104] = q
    address = lba + 150                              # two-second offset of the first track
    minutes, rest = divmod(address, 75 * 60)
    seconds, frames = divmod(rest, 75)
    sector[12:16] = bytes([bcd(minutes), bcd(seconds), bcd(frames), 2])
    return bytes(sector)


def system_cnf(vmode):
    lines = ["BOOT2 = cdrom0:\\CEBOOT.ELF;1", "VER = 1.00", f"VMODE = {vmode}"]
    return ("\r\n".join(lines) + "\r\n").encode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--elf", required=True, help="the loader (out/ceboot.elf)")
    parser.add_argument("--nk", required=True, help="the image (out/ce/NK.BIN)")
    parser.add_argument("--iso", help="write a 2048-byte-sector image here (DVD-R, emulators)")
    parser.add_argument("--bin", help="write a Mode 2 CD image here, and a .cue next to it (CD-R)")
    parser.add_argument("--vmode", default="PAL", choices=("PAL", "NTSC"))
    parser.add_argument("--sound", help="sound module (default: PS2SND.IRX next to the loader, if present)")
    arguments = parser.parse_args()
    if not arguments.iso and not arguments.bin:
        parser.error("give --iso, --bin or both")

    files = [("SYSTEM.CNF", system_cnf(arguments.vmode)),
             ("CEBOOT.ELF", Path(arguments.elf).read_bytes()),
             ("NK.BIN", Path(arguments.nk).read_bytes())]
    sound_file = Path(arguments.sound) if arguments.sound else Path(arguments.elf).with_name("PS2SND.IRX")
    if arguments.sound or sound_file.is_file():
        files.append(("PS2SND.IRX", sound_file.read_bytes()))
        notice = Path(__file__).resolve().parent.parent / "docs" / "Freedoom-audio-license.txt"
        if notice.is_file():
            files.append(("FREEDOOM.TXT", notice.read_bytes()))
    layout = Layout(files, datetime.datetime.now().replace(microsecond=0))

    if arguments.iso:
        with open(arguments.iso, "wb") as iso:
            for data, _ in layout.sectors():
                iso.write(data)
        print(f"{arguments.iso}: {layout.total} sectors, {layout.total * SECTOR} bytes")
    if arguments.bin:
        bin_path = Path(arguments.bin)
        with open(bin_path, "wb") as image:
            for lba, (data, submode) in enumerate(layout.sectors()):
                image.write(raw_sector(lba, data, submode))
        cue = bin_path.with_suffix(".cue")
        cue.write_text(f'FILE "{bin_path.name}" BINARY\r\n'
                       "  TRACK 01 MODE2/2352\r\n"
                       "    INDEX 01 00:00:00\r\n", encoding="ascii")
        print(f"{bin_path}: {layout.total} sectors, {layout.total * RAW_SECTOR} bytes; {cue}")
    for name, data, sector in layout.files:
        print(f"  {name:12s} sector {sector:6d}, {len(data)} bytes")


if __name__ == "__main__":
    main()
