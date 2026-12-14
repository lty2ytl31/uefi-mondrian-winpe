#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the Android v4 boot image, sparse userdata and host resparse pieces.

This verifier never connects to a device. Inputs are ordinary files.
"""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import layout as m

LENGTH = (m.WINDOW-m.USER+m.DISK)*m.BS
LIMIT = 768*1024**2


def sparse_digest(files, split=False):
    # Each piece carries the logical length, with skips at the two ends.
    # Require a complete, ordered, nonoverlapping set of physical writes.
    digest = hashlib.sha256()
    total = 0
    for name in files:
        size = m.regular(name).stat().st_size
        if split:
            m.check(size <= LIMIT, ('excessive transfer size', name))
        with name.open('rb') as f:
            h = struct.unpack('<I4H4I', f.read(28))
            m.check(h[:7] == (0xed26ff3a, 1, 0, 28, 12, m.BS, LENGTH//m.BS)
                    and not h[8], ('sparse header', name, h))
            cursor = raw = fills = skips = 0
            for i in range(h[7]):
                kind, reserved, blocks, chunk_size = struct.unpack('<2H2I', f.read(12))
                n = blocks*m.BS
                m.check(0 < n <= LENGTH-cursor and not reserved, ('invalid chunk', i))
                if kind == 0xcac3:
                    m.check(split and chunk_size == 12 and i in (0, h[7]-1),
                            ('unexpected skip', i))
                    skips += 1
                else:
                    m.check(cursor == total, ('gap or overlap', cursor, total))
                    m.check(kind in (0xcac1, 0xcac2), ('unknown chunk', kind))
                    m.check(chunk_size == 12+(n if kind == 0xcac1 else 4), 'encoded size')
                    if kind == 0xcac1:
                        raw += 1
                        fill = None
                    else:
                        fills += 1
                        fill = f.read(4)
                        m.check(len(fill) == 4, 'short fill')
                    remaining = n
                    while remaining:
                        length = min(4*1024*1024, remaining)
                        data = f.read(length) if fill is None else fill*(length//4)
                        m.check(len(data) == length, 'truncated data')
                        digest.update(data)
                        remaining -= length
                    total += n
                cursor += n
            m.check(cursor == LENGTH and raw+fills and f.tell() == size, 'sparse end')
            print(name.name, size, 'bytes, RAW', raw, 'FILL', fills, 'SKIP', skips)
    m.check(total == LENGTH, 'incomplete transfer set')
    return digest.hexdigest()


def file_digest(path, start, length):
    digest = hashlib.sha256()
    with m.regular(path).open('rb') as f:
        f.seek(start)
        while length:
            data = f.read(min(length, 4*1024*1024))
            m.check(len(data), 'short read')
            digest.update(data)
            length -= len(data)
    return digest.hexdigest()


def verify(boot, raw, sparse, model, record, shim, fd, dtb, pieces):
    drives = json.loads(m.regular(record).read_text())['drives']
    for name, lun, start, length in [
            ('boot_b', 4, 456747, m.regular(boot).stat().st_size),
            ('userdata', 0, m.USER, LENGTH)]:
        parts = [(d['lun'], d['table']['sectorsize'], p['start'], p['size'])
                 for d in drives for p in d['table']['partitions'] if p['name'] == name]
        m.check(len(parts) == 1 and parts[0][:3] == (lun, m.BS, start)
                and 0 < length <= parts[0][3]*m.BS and not length % m.BS,
                ('target geometry', name, parts))
        print('PASS', name, length, 'of', parts[0][3]*m.BS, 'bytes')
    data = boot.read_bytes()
    magic, size, ramdisk, osver, header, *fields = struct.unpack('<8s9I', data[:44])
    sig, = struct.unpack_from('<I', data, 1580)
    m.check(magic == b'ANDROID!' and not ramdisk and not osver and header == 1584 and
            fields == [0, 0, 0, 0, 4] and sig == m.BS and not any(data[44:1580]) and
            len(data) == m.BS+((size+m.BS-1)//m.BS)*m.BS+sig and
            not any(data[m.BS+size:]), 'unexpected boot v4 header or signature')
    kernel = data[m.BS:m.BS+size]
    tree = m.regular(dtb).read_bytes()
    m.check(tree and kernel.endswith(tree) and
            gzip.decompress(kernel[:-len(tree)]) == m.regular(shim).read_bytes() +
            m.regular(fd, 0x300000).read_bytes(), 'BootShim, UEFI or DTB mismatch')
    print('PASS boot image v4, BootShim, UEFI FD, DTB, empty ramdisk')
    base = file_digest(m.regular(raw, LENGTH), 0, LENGTH)
    print('Raw SHA256', base)
    m.check(file_digest(m.regular(model, m.LU*m.BS), m.USER*m.BS, LENGTH) == base,
            'raw/model payload mismatch')
    print('PASS UFS model userdata payload identical')
    m.check(sparse_digest([sparse]) == base, 'sparse expansion mismatch')
    print('PASS sparse expansion identical, no skipped blocks')
    if pieces:
        m.check(sparse_digest(pieces, True) == base, 'reassembled transfer set mismatch')
        print('PASS reassembled', len(pieces), 'transfer pieces, all blocks identical')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ('boot', 'raw', 'sparse', 'model', 'record', 'shim', 'fd', 'dtb'):
        ap.add_argument(arg, type=Path)
    ap.add_argument('pieces', type=Path, nargs='*')
    verify(**vars(ap.parse_args()))
