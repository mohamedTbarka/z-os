#!/usr/bin/env python3
"""Wrap a boot image in a bootable CD image (ISO 9660 with El Torito).

    mkiso.py boot.img out.iso

The image is stored as the file Z.IMG, starting at sector IMAGE_LBA, and is
booted without emulation: the BIOS loads its first 2048 bytes at 0x7C00 and
the boot sector reads the rest from the CD itself. boot/boot.asm is built
with the same IMAGE_LBA.
"""

import struct
import sys

SECTOR = 2048
PVD, BOOT_RECORD, TERMINATOR, CATALOG, ROOT, PATH_L, PATH_M, IMAGE_LBA = 16, 17, 18, 19, 20, 21, 22, 24


def both16(v):
    return struct.pack('<H', v) + struct.pack('>H', v)


def both32(v):
    return struct.pack('<I', v) + struct.pack('>I', v)


def record(name, lba, size, is_dir):
    """A directory entry."""
    name += b'\0' * (1 - len(name) % 2)             # pad the entry to an even length
    return (bytes([33 + len(name), 0]) + both32(lba) + both32(size) + bytes(7) +
            bytes([2 if is_dir else 0, 0, 0]) + both16(1) + bytes([len(name.rstrip(b'\0')) or 1]) + name)


def main():
    src, out = sys.argv[1], sys.argv[2]
    image = open(src, 'rb').read()
    image += bytes(-len(image) % SECTOR)
    total = IMAGE_LBA + len(image) // SECTOR
    iso = bytearray(total * SECTOR)

    def put(lba, data):
        iso[lba * SECTOR:lba * SECTOR + len(data)] = data

    root = record(b'\0', ROOT, SECTOR, True)
    directory = root + record(b'\1', ROOT, SECTOR, True) + record(b'Z.IMG;1', IMAGE_LBA, len(image), False)

    pvd = bytearray(SECTOR)
    pvd[0:7] = b'\1CD001\1'
    pvd[8:40] = b' ' * 32
    pvd[40:72] = b'Z'.ljust(32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(SECTOR)
    pvd[132:140] = both32(10)
    pvd[140:144] = struct.pack('<I', PATH_L)
    pvd[148:152] = struct.pack('>I', PATH_M)
    pvd[156:190] = root
    pvd[190:813] = b' ' * 623
    for at in (813, 830, 847, 864):
        pvd[at:at + 17] = b'0' * 16 + b'\0'
    pvd[881] = 1
    put(PVD, pvd)

    put(BOOT_RECORD, b'\0CD001\1' + b'EL TORITO SPECIFICATION'.ljust(64, b'\0') + struct.pack('<I', CATALOG))
    put(TERMINATOR, b'\xffCD001\1')

    # Boot catalog: a validation entry whose 16-bit words add up to zero, then
    # the entry to boot: no emulation, load four 512-byte blocks.
    validation = bytearray(b'\1\0\0\0' + b'Z'.ljust(24, b'\0') + b'\0\0\x55\xaa')
    words = struct.unpack('<16H', validation)
    validation[28:30] = struct.pack('<H', -sum(words) & 0xFFFF)
    put(CATALOG, bytes(validation) + struct.pack('<BBHBBHI', 0x88, 0, 0, 0, 0, 4, IMAGE_LBA))

    put(ROOT, directory)
    put(PATH_L, struct.pack('<BBIH', 1, 0, ROOT, 1) + b'\0\0')
    put(PATH_M, struct.pack('>BBIH', 1, 0, ROOT, 1) + b'\0\0')
    put(IMAGE_LBA, image)

    open(out, 'wb').write(iso)


main()
