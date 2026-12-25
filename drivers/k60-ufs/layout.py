#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compose *new regular files* for an isolated K60 userdata window and QEMU."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import uuid
from zlib import crc32

BS = 4096
LU, USER, LAST = 124212224, 3115520, 124212216
BOOT, GAP = 320 * 256, 256
FAT_BLOCKS = BOOT - 2*GAP
BOOT_ID = '6daf9ecc-3247-49d6-935c-301521601774'
EFI_ID = '42c47a6c-0d38-4a23-9787-6b338ab7e538'
ESP = 'c12a7328-f81f-11d2-ba4b-00a0c93ec93b'
WINDOW = USER + BOOT + GAP
START, COUNT = 256, 16 * 262144
DISK = START + COUNT + 256
DISK_ID = '3b7fcdfd-83fc-4071-b47f-d6c06ba652b4'
PART_ID = 'ea6c54d1-4c65-4262-a6b4-ed59cfe40790'
BASIC = 'ebd0a0a2-b9e5-4433-87c0-68b6b72699c7'
ANDROID = '1b81e7e6-f50d-419b-a739-2aeef8da3335'
NAMESPACE = uuid.UUID('42a8635b-5afc-4215-9d9f-7bba84992eee')


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


def regular(path, size=None):
    mode = path.lstat()
    check(stat.S_ISREG(mode.st_mode), f'not a regular file: {path}')
    if size is not None:
        check(mode.st_size == size, f'unexpected length: {path}')
    return path


def guid(value):
    return uuid.UUID(str(value)).bytes_le


def entry(type_id, identifier, lo, hi, name):
    return struct.pack('<16s16sQQQ72s', guid(type_id), guid(identifier), lo, hi, 0,
                       name.encode('utf-16le'))


def tables(n, identifier, entries, outer=False):
    last, count = (LAST, 64) if outer else (n-6, 128)
    data = b''.join(entries).ljust(count*128, b'\0')
    check(len(data) == count * 128, 'too many GPT entries')

    def header(here, other, table):
        h = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92,
                      0, 0, here, other, 6, last, guid(identifier), table, count,
                      128, crc32(data)))
        struct.pack_into('<I', h, 16, crc32(h))
        return h.ljust(BS, b'\0')

    mbr = bytearray(BS)
    struct.pack_into('<B3sB3sII', mbr, 446, 0, b'\0\2\0', 0xee, b'\xff'*3, 1, n-1)
    mbr[510:512] = b'\x55\xaa'
    return {0: mbr, 1: header(1, n-1, 2), 2: data, last+1: data,
            n-1: header(n-1, 1, last+1)}


def inner():
    return tables(DISK, DISK_ID, [entry(BASIC, PART_ID, START,
                                       START+COUNT-1, 'userdata')])


def outer(record=None):
    # Use geometry from an optional read-only JSON capture. Never open the
    # device paths in it. Replace device identifiers with synthetic values.
    partitions = []
    if record:
        drive = json.loads(regular(record).read_text())['drives'][0]
        p = drive['table']
        check(drive['lun'] == 0 and drive['capacity_bytes'] == LU * BS and
              p['sectorsize'] == BS and p['firstlba'] == 6 and p['lastlba'] == LAST
              and len(p['partitions']) == 37, 'unexpected reference geometry')
        for part in p['partitions']:
            partitions.append((part['type'], part['start'],
                               part['start']+part['size']-1, part['name']))
    else:
        bounds = [6 + (USER-6)*i//36 for i in range(37)]
        for i in range(36):
            partitions.append((NAMESPACE, bounds[i], bounds[i+1]-1, f'guard{i}'))
        partitions.append((ANDROID, USER, LAST, 'userdata'))
    items = [entry(t, uuid.uuid5(NAMESPACE, 'entry%d' % i), lo, hi, name)
             for i, (t, lo, hi, name) in enumerate(partitions)]
    return tables(LU, NAMESPACE, items, outer=True)


def seal():
    payload = struct.pack('<8s5I16s16s', b'K60UFS01', USER, WINDOW, DISK,
                          START, COUNT, guid(DISK_ID), guid(PART_ID))
    return (payload + struct.pack('<I', crc32(payload))).ljust(BS, b'\0')


def put(f, block, data):
    f.seek(block*BS)
    check(f.write(data) == len(data), 'short write')


def copy(f, name, block, count):
    path = regular(name, count*BS)
    with path.open('rb') as source:
        f.seek(block*BS)
        zeros = bytes(1024*1024)
        remaining = count*BS
        while remaining:
            buf = source.read(min(remaining, len(zeros)))
            check(buf, 'short input')
            if buf == zeros:
                f.seek(len(buf), os.SEEK_CUR)
            else:
                check(f.write(buf) == len(buf), 'short output')
            remaining -= len(buf)


def bcd(source, output):
    import hivex
    raw = regular(source).read_bytes()
    check(hashlib.sha256(raw).hexdigest() ==
          '578c1b9c840c6966ccf2ff1e4e3934679dbabbd30ad9c7afa4e65c3ad329869b',
          'use the verified flat BYDJ v4 BCD')
    old_disk = guid('d3d2d22a-ecd7-444e-831b-7f7de78c1d99')
    old_part = guid('a6627904-a2a2-4e8b-b8af-65573ed81723')
    h = hivex.Hivex(str(source))
    root = h.root()
    for key in ('Objects', '{7619dcc9-fafe-11d9-b411-000476eba25f}', 'Elements'):
        root = h.node_get_child(root, key)
        check(root, 'BCD loader missing')
    def element(key):
        return h.value_value(h.node_get_value(h.node_get_child(root, key), 'Element'))[1]
    check(element('16000049') == element('26000022') == b'\1',
          'expected test-signing and WinPE flags')
    device = element('11000001')
    check(len(device) == 88 and device == element('21000001') and
          device[32:48] == old_part and device[56:72] == old_disk and
          raw.count(device) == 2, 'unexpected BCD partition')
    changed = device.replace(old_part, guid(PART_ID)).replace(old_disk, guid(DISK_ID))
    with output.open('xb') as out:
        out.write(raw.replace(device, changed))
    h = hivex.Hivex(str(output))
    root = h.root()
    for key in ('Objects', '{7619dcc9-fafe-11d9-b411-000476eba25f}', 'Elements'):
        root = h.node_get_child(root, key)
    check(element('11000001') == element('21000001') == changed, 'BCD readback failed')


V2_START = BOOT-GAP + 16*256
V2_COUNT = 128*262144
V2_DISK = V2_START + V2_COUNT + GAP


def system_size(gib):
    global V2_COUNT, V2_DISK
    check(type(gib) is int and gib in (128,461), 'unsupported volume size')
    V2_COUNT = gib * 262144
    V2_DISK = V2_START + V2_COUNT + GAP
    check(WINDOW + V2_DISK <= LAST + 1, 'userdata boundary')

def system_tables():
    parts = [entry(ESP, EFI_ID, GAP, BOOT-GAP-1, 'K60BOOT'),
             entry('e3c9e316-0b5c-4db8-817d-f92df00215ae',
                   '69415287-7d43-40d2-834e-6558b91f7043', BOOT-GAP, V2_START-1, 'MSR'),
             entry(BASIC, PART_ID, V2_START, V2_START+V2_COUNT-1, 'Windows')]
    return tables(V2_DISK, DISK_ID, parts)


def system_seal():
    payload = struct.pack('<8s5I16s16s', b'K60UFS02', USER, WINDOW, V2_DISK,
                          V2_START, V2_COUNT, guid(DISK_ID), guid(PART_ID))
    return (payload + struct.pack('<I', crc32(payload))).ljust(BS, bytes(1))


def build(args):
    if args.action == 'bcd':
        return bcd(args.source, args.output)
    if args.action == "system": system_size(args.gib)
    with args.output.open('xb') as f:
        if args.action == 'system':
            # New userdata-relative regular file only. Leave seal absent on failure.
            base = WINDOW-USER
            f.truncate((base+V2_DISK)*BS)
            for block, data in system_tables().items():
                put(f, base+block, data)
            for path,start,n,offset,tag in [(args.fat,GAP,FAT_BLOCKS,82,b'FAT32   '),
                                            (args.ntfs,V2_START,V2_COUNT,3,b'NTFS    ')]:
                with regular(path,n*BS).open('rb') as volume:
                    sector = volume.read(BS)
                check(sector[offset:offset+8]==tag and sector[11:13]==bytes([0,16])
                      and sector[510:512]==bytes([85,170]),'invalid filesystem')
                check(struct.unpack_from('<I',sector,32)[0]==n if start==GAP else
                      sector[13]==1 and struct.unpack_from('<Q',sector,40)[0]==n-1,'volume size')
                copy(f,path,base+start,n)
            f.flush()
            os.fsync(f.fileno())
            put(f,base-1,system_seal())
        elif args.action == 'disk':
            # Exactly one GPT partition. No visible ESP, recovery or MSR.
            f.truncate(DISK*BS)
            for block, data in inner().items():
                put(f, block, data)
            copy(f, args.ntfs, START, COUNT)
        elif args.action == 'boot':
            # AAVMF and the K60 get a real HD() path for the BCD volume.
            # This entire disk is excluded from Windows address translation.
            f.truncate(BOOT*BS)
            esp = entry(ESP, EFI_ID, GAP, GAP+FAT_BLOCKS-1, 'K60BOOT')
            for block, data in tables(BOOT, BOOT_ID, [esp]).items():
                put(f, block, data)
            copy(f, args.fat, GAP, FAT_BLOCKS)
        elif args.action == 'payload':
            f.truncate((WINDOW-USER+DISK)*BS)
            copy(f, args.boot, 0, BOOT)
            put(f, WINDOW-USER-1, seal())
            copy(f, args.disk, WINDOW-USER, DISK)
        elif args.action == 'model':
            f.truncate(LU*BS)
            for block, data in outer(args.record).items():
                put(f, block, data)
            for block in (6, USER-1, WINDOW+DISK, LAST):
                put(f, block, (f'K60GUARD{block}'.encode()*BS)[:BS])
            copy(f, args.payload, USER, WINDOW-USER+DISK)
        f.flush()
        os.fsync(f.fileno())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    for name, inputs in [('bcd', ['source']), ('disk', ['ntfs']), ('boot', ['fat']),
                         ('payload', ['boot', 'disk']), ('system', ['fat','ntfs']), ('model', ['payload'])]:
        cmd = sub.add_parser(name)
        for arg in inputs:
            cmd.add_argument(arg, type=Path)
        if name == 'system':
            cmd.add_argument('--gib',type=int,choices=(128,461),default=128)
        if name == 'model':
            cmd.add_argument('--record', type=Path)
        cmd.add_argument('output', type=Path)
    build(parser.parse_args())
