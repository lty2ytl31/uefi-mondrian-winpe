#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check K60 WinPE hardware tables and the memory map inside a boot v4 image."""

import argparse
import lzma
import re
import struct
import subprocess
import tempfile
import uuid
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ACPI_FILE = uuid.UUID('7e374e25-8e01-4fee-87f2-390c23c606cd').bytes_le
LZMA_GUID = uuid.UUID('ee4e5898-3914-4259-9d6e-dc7bd79403cf').bytes_le
REGION = struct.Struct('<32sQQIIIII4x')
GIB = 1 << 30


def check(ok, msg):
    if not ok:
        raise ValueError(msg)


def payload(image):
    data = image.read_bytes()
    size, ramdisk = struct.unpack_from('<II', data, 8)
    check(data[:8] == b'ANDROID!' and data[40:44] == b'\x04\0\0\0', 'boot v4')
    header_size, = struct.unpack_from('<I', data, 20)
    signature_size, = struct.unpack_from('<I', data, 1580)
    check(header_size == 1584 and signature_size == 4096, 'boot header sizes')
    check(not ramdisk and size and len(data) == 4096 + ((size + 4095) & ~4095) + signature_size,
          'unexpected boot payload')
    gzip = zlib.decompressobj(31)
    blob = gzip.decompress(data[4096:4096+size], 4 << 20)
    check(gzip.eof and gzip.unused_data == (ROOT / 'Resources/DTBs/mondrian.dtb').read_bytes(), 'DTB')
    check(blob[:-0x300000] == (ROOT / 'BootShim/BootShim.bin').read_bytes(), 'BootShim')
    fd = blob[-0x300000:]
    pos = fd.rindex(LZMA_GUID)
    check(fd[40:44] == b'_FVH' and fd[pos+16:pos+18] == b'\x18\0', 'FD encapsulation')
    lz = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE, memlimit=64 << 20)
    fv = lz.decompress(fd[pos+20:], max_length=6 << 20)
    check(lz.eof and fv[48:52] == b'_FVH', 'FVMAIN')
    return fd, fv


def read_tables(fv, userdata=False):
    p = fv.rindex(ACPI_FILE)
    end = p + int.from_bytes(fv[p+20:p+23], 'little')
    check(fv[p+18] == 2 and end <= len(fv), 'ACPI file header')
    p += 24
    tables = {}
    while p < end:
        size = int.from_bytes(fv[p:p+3], 'little')
        check(4 <= size <= end-p, 'FFS section')
        if fv[p+3] == 0x19:
            raw = fv[p+4:p+size]
            key, length = struct.unpack_from('<4sI', raw)
            if userdata and key == b'SSDT' and raw[16:24] == b'K60UFS01':
                key = b'K60UFS01'
            if userdata and key == b'SSDT' and raw[16:24] == b'K60TS001':
                key = b'K60TS001'
            check(36 <= length <= len(raw) and key not in tables, 'ACPI length or duplicate')
            table = raw[:length]
            if key in (b'APIC', b'PPTT', b'SRAT'):
                # AcpiPlatformDxe computes these checksums during installation.
                check(table[9] == 0, 'unexpected ASLC checksum field')
            else:
                check(sum(table) % 256 == 0, f'{key} checksum')
            tables[key] = table
        p += (size+3) & ~3
    return tables


def memory_ranges(fd, fv, gib):
    # Read the linked descriptor array in SEC and compare all DXE copies.
    first = b'HYP'.ljust(32, b'\0')
    start = fd.index(first)
    records, usable = [], []
    conventional = {}
    for pos in range(start, start+128*REGION.size, REGION.size):
        name, addr, length, hob, res, caps, kind, attr = REGION.unpack_from(fd, pos)
        label = name.rstrip(b'\0')
        if addr >= 0x80000000:
            check(length and addr % 4096 == length % 4096 == 0, f'alignment {label}')
            records.append((addr, addr+length, label))
            if (hob, res) == (1, 0) and kind in (4, 7):  # AddMem, SYS_MEM, BsData or Conv
                usable.append((addr, addr+length))
                if kind == 7:
                    check((caps, attr) == (0x703c07, 1), f'DDR attributes {label}')
                    conventional[label] = (addr, addr+length)
        if label == b'ADSP SMEM Mutex':
            break
    else:
        raise ValueError('incomplete descriptor array')
    array = fd[start:pos+REGION.size]
    check(fv.count(array) == fv.count(first) == 15, 'missing or inconsistent DXE memory maps')
    high = (0xa40000000 - gib * GIB, 0xa40000000)
    check(conventional == {b'DXE Heap': (0xc7000000, 0xdf000000), b'XNU High Arena': high},
          'unexpected conventional memory')
    ordered = sorted(records)
    for a, b in zip(ordered, ordered[1:]):
        check(a[1] <= b[0], f'DDR overlap {a}, {b}')
    merged = []
    for lo, hi in sorted(usable):
        if merged and merged[-1][1] == lo:
            lo = merged.pop()[0]
        merged.append((lo, hi))
    check(merged == [(0xa7400000, 0xa7901000), (0xa7902000, 0xa7905000),
                     (0xa790d000, 0xa8300000), (0xc7000000, 0xdf000000),
                     high], 'unexpected DDR layout')
    print(f'{fv.count(array)+1} matching maps. High DDR {gib} GiB, low conventional 384 MiB.')
    return merged


def affinity(tables, ranges, msi16=False):
    madt, srat, pptt = (tables[key] for key in (b'APIC', b'SRAT', b'PPTT'))
    frame = struct.pack('<BBHIQIHH', 13, 24, 0, 0, 0x17110000, 1, 16, 800) if msi16 else b''
    check(len(madt) == 728 + len(frame) and madt[8] == 5 and madt[728:] == frame, 'MADT layout')
    check(len(srat) == 204 + 40 * len(ranges) and srat[8] == 3 and
          srat[36:48] == bytes([1])+bytes(11), 'SRAT header')
    check(len(pptt) == 216 and pptt[8] == 3, 'PPTT header')
    check(struct.unpack_from('<BBHIIII', pptt, 36) == (0, 20, 0, 1, 0, 0, 0), 'physical package')
    for uid, clock in enumerate([0, 0, 0, 0, 1, 1, 1, 2]):
        p = 44 + 80*uid
        check(struct.unpack_from('<BB6xII', madt, p) == (11, 80, uid, 1), f'GICC {uid}')
        check(struct.unpack_from('<QQB', madt, p+60) ==
              (0x17180000+uid*0x40000, uid*0x100, clock), f'GICR/MPIDR/class {uid}')
        check(struct.unpack_from('<BBIIII', srat, 48+18*uid) ==
              (3, 18, 0, uid, 1, clock), f'GICC affinity {uid}')
        check(struct.unpack_from('<BBHIIII', pptt, 56+20*uid) ==
              (0, 20, 0, 10, 36, uid, 0), f'core {uid}')
    check(struct.unpack_from('<BB2xIQ', madt, 708) == (15, 20, 0, 0x17140000), 'MADT ITS')
    check(struct.unpack_from('<BBIHI', srat, 192) == (4, 12, 0, 0, 0), 'SRAT ITS')
    for i, (lo, hi) in enumerate(ranges):
        check(struct.unpack_from('<BBIHQQIIQ', srat, 204+40*i) ==
              (1, 40, 0, 0, lo, hi-lo, 0, 1, 0), f'SRAT range {i}')
    print('SRAT matches all usable map intervals, MADT and ITS. PPTT has one package and eight cores.')


def touch_aml(tables, switch=None):
    commands = [fr'evaluate \_SB.TSC0.{key}' for key in ('_HID','_UID','_STA','_CCA','_CRS')]
    with tempfile.TemporaryDirectory() as folder:
        paths = []
        for key in (b'DSDT', b'SSDT', b'K60UFS01', b'K60TS001'):
            if key==b'SSDT' and key not in tables: continue
            path = Path(folder) / (key.decode()+'.aml')
            path.write_bytes(tables[key])
            paths.append(path)
        if switch:
            paths.append(Path(folder)/"switch.aml")
            paths[-1].write_bytes(switch)
        log = subprocess.check_output(['acpiexec', '-b', ';'.join(commands), *paths],
                                      stderr=subprocess.STDOUT, text=True)
    check('failed' not in log.lower() and 'ACPI Error' not in log, log)
    check(log.count('= "K60T9916"') == 1 and
          [int(s,16) for s in re.findall(r'\[Integer\] = ([0-9A-F]+)',log)] == [0,15,0], log)
    expected = [(0x0f110000,0x6000),(0x0f147000,0x1000),(0x17a20000,0x2000)]
    if switch: expected.pop()
    crs = b''.join(struct.pack('<BHBII',0x86,9,1,*row) for row in expected)+b'\x79\x00'
    raw = re.findall(r'^\s*[0-9A-F]{4}: ([0-9A-F ]+)', log.split('[Buffer] Length ')[-1], re.M)
    check(bytes.fromhex(''.join(raw)) == crs, 'GT9916 resources')
    print("GT9916 pins only, no RSC" if switch else 'AML K60T9916, TLMM 16-21 and 71 plus DRV2 verified with private UFS.')


def ufs_aml(tables):
    names = ('_HID', '_UID', '_STA', '_CCA', '_CRS')
    commands = [fr'evaluate \_SB.UFS0.{s}' for s in names]
    with tempfile.TemporaryDirectory() as folder:
        paths = []
        for key in (b'DSDT', b'SSDT', b'K60UFS01'):
            if key==b'SSDT' and key not in tables: continue
            path = Path(folder) / (key.decode()+'.aml')
            path.write_bytes(tables[key])
            paths.append(path)
        log = subprocess.check_output(['acpiexec', '-b', ';'.join(commands), *paths],
                                      stderr=subprocess.STDOUT, text=True)
    check('failed' not in log.lower() and 'ACPI Error' not in log, log)
    check(log.count('= "K60U0001"') == 1 and
          all(b'QCOM24A5' not in tbl for tbl in tables.values()), 'UFS identity')
    values = [int(s, 16) for s in re.findall(r'\[Integer\] = ([0-9A-F]+)', log)]
    check(values == [0, 15, 0], 'UFS UID/status/coherency')
    crs = struct.pack('<BHBII', 0x86,9,1,0x01d84000,0x15000)
    crs += struct.pack('<BHBBI', 0x89,6,1,1,297) + b'\x79\x00'
    raw = re.findall(r'^\s*[0-9A-F]{4}: ([0-9A-F ]+)', log.split('[Buffer] Length ')[-1], re.M)
    check(bytes.fromhex(''.join(raw)) == crs, 'UFS resources')
    print('AML K60U0001, noncoherent MMIO 0x01d84000+0x15000, GSI 297 verified.')


def aml(tables, a730=False, switch=None):
    checks = ['_UID', '_STA', '_PXM', '_CCA', '_CLS', '_HID', '_STR', '_CRS']
    commands = [fr'evaluate \_SB.CPU{i}.{key}' for i in range(8) for key in ('_UID', '_STA', '_HID')]
    if b"SSDT" in tables: commands.extend(fr'evaluate \_SB.GPU0.{key}' for key in checks)
    with tempfile.TemporaryDirectory() as folder:
        paths = []
        for key in (b'DSDT', b'SSDT'):
            if key==b'SSDT' and key not in tables: continue
            path = Path(folder) / (key.decode()+'.aml')
            path.write_bytes(tables[key])
            paths.append(path)
        if switch:
            paths.append(Path(folder)/"switch.aml")
            paths[-1].write_bytes(switch)
        log = subprocess.check_output(['acpiexec', '-b', ';'.join(commands), *paths],
                                      stderr=subprocess.STDOUT, text=True)
    check('failed' not in log.lower() and 'ACPI Error' not in log, log)
    values = [int(s, 16) for s in re.findall(r'\[Integer\] = ([0-9A-F]+)', log)]
    if b"SSDT" not in tables:
        check(values == [v for uid in range(8) for v in (uid,15)] and log.count('= "ACPI0007"')==8,'CPU AML')
        print("PASS CPU0-7 without GPU or panel")
        return
    check(values == [v for uid in range(8) for v in (uid, 15)]+[0, 15, 0, 0, 3, 2, 0], 'AML values')
    check(log.count('= "ACPI0007"') == 8 and '= "K60G0730"' in log, 'AML IDs')
    fields = []
    for section in log.split('[Buffer] Length ')[1:]:
        raw = re.findall(r'^\s*[0-9A-F]{4}: ([0-9A-F ]+)', section, re.M)
        fields.append(bytes.fromhex(''.join(raw)))
    regions = [(0x03d00000, 0x40000), (0x03d9e000, 0x1000), (0x03d61000, 0x800)]
    if a730:
        regions = [(0x03d00000, 0x40000), (0x03d40000, 0x10000), (0x03d50000, 0x10000),
                   (0x03d61000, 0x800), (0x03d68000, 0x37000), (0x03da0000, 0x40000),
                   (0x0b290000, 0x10000)]
    if switch:
        regions.extend([(0x3de9000,4096),(0x3ded000,4096)])
    crs = b''.join(struct.pack('<BHBII', 0x86, 9, 1, *r) for r in regions)
    irqs = [332,336,337] if a730 else [332]
    crs += b''.join(struct.pack('<BHBBI', 0x89, 6, 1, 1, i) for i in irqs) + b'\x79\x00'
    check(fields == ['Qualcomm Adreno 730 (SM8475)\0'.encode('utf-16le'), crs], 'GPU _STR or _CRS')
    print(f'AML CPU0-7, GPU0 K60G0730, Adreno 730, {len(regions)} MMIO windows and GSIV {irqs} verified.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--high-gib', type=int, required=True, choices=(5, 8))
    args = parser.parse_args()
    fd, fv = payload(args.image)
    tables = read_tables(fv)
    check(set(tables) == {b'FACP', b'APIC', b'GTDT', b'DSDT', b'SSDT', b'PPTT', b'SRAT'}, 'ACPI set')
    affinity(tables, memory_ranges(fd, fv, args.high_gib))
    aml(tables)


if __name__ == '__main__':
    main()
