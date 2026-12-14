#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the exact freestanding C checks on a sparse test LUN."""
import ctypes as c
import random
import sys
from pathlib import Path
from struct import pack_into

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import layout as m

U, P, Q = c.c_uint32, c.c_void_p, c.c_uint64
Read = c.CFUNCTYPE(c.c_int, P, U, U, P)
lib = c.CDLL(sys.argv[1])
lib.probe.argtypes = [Read, P, Q, U]
lib.translate.argtypes = [Q, U, c.c_int, P]
scratch = c.create_string_buffer(10*m.BS)
disk = m.regular(Path(sys.argv[2]), m.LU*m.BS).open('rb')
seen = []
overlay = {}
bad = None
checks = 0


@Read
def transfer(_, lba, count, out):
    seen.append((lba, count))
    if lba == bad:
        return 0
    disk.seek(lba*m.BS)
    data = overlay.get(lba, disk.read(count*m.BS))
    if len(data) != count*m.BS:
        return 0
    c.memmove(out, bytes(data), len(data))
    return 1


def expect(error, blocks=m.LU, size=m.BS):
    global checks
    seen.clear()
    result = lib.probe(transfer, scratch, blocks, size)
    m.check(result == error, (result, error, seen))
    checks += 1


expect(0)
reads = list(seen)
for bad, count in reads:
    m.check(lib.probe(transfer, scratch, m.LU, m.BS) != 0, ('I/O fault', bad))
    checks += 1
bad = None
for blocks, size in [(m.LU-1, m.BS), (m.LU, 512), (2**64-1, m.BS)]:
    expect(1, blocks, size)
    m.check(not seen, 'I/O before capacity gate')
for lba, count in reads:
    disk.seek(lba*m.BS)
    buf = bytearray(disk.read(count*m.BS))
    buf[{m.USER+256: 82, m.WINDOW: 450, m.WINDOW+m.START: 3}.get(lba, 0)] ^= 1
    overlay[lba] = buf
    m.check(lib.probe(transfer, scratch, m.LU, m.BS) != 0, ('mutation', lba))
    checks += 1
    overlay.clear()
for changes in ('second', 'displaced', 'wrongtype', 'readonly', 'shrink'):
    entry = bytearray(m.inner()[2][:128])
    table = [entry]
    if changes == 'second':
        table.append(m.entry(m.BASIC, m.NAMESPACE, 16, 32, 'Android'))
    if changes == 'displaced':
        pack_into('<Q', entry, 32, m.START-1)
    if changes == 'wrongtype':
        entry[:16] = m.guid(m.ANDROID)
    if changes == 'readonly':
        pack_into('<Q', entry, 48, 1 << 60)
    if changes == 'shrink':
        pack_into('<Q', entry, 40, m.START+m.COUNT-2)
    for block, data in m.tables(m.DISK, m.DISK_ID, table).items():
        overlay[m.WINDOW+block] = data
    expect(5)
    overlay.clear()
for change in ('second', 'start', 'type', 'id', 'name'):
    part = bytearray(m.entry(m.ESP, m.EFI_ID, m.GAP, m.GAP+m.FAT_BLOCKS-1, 'K60BOOT'))
    entries = [part]
    if change == 'second':
        entries.append(m.entry(m.BASIC, m.NAMESPACE, 16, 32, 'hidden'))
    else:
        part[{'start': 32, 'type': 0, 'id': 16, 'name': 56}[change]] ^= 1
    for block, data in m.tables(m.BOOT, m.BOOT_ID, entries).items():
        overlay[m.USER+block] = data
    expect(7)
    overlay.clear()
for change in ('overlap', 'duplicate', 'name', 'type', 'start', 'tail'):
    arr = m.outer()[2]
    table = [bytearray(arr[i*128:i*128+128]) for i in range(37)]
    if change == 'overlap':
        pack_into('<Q', table[35], 40, m.USER)
    if change == 'duplicate':
        table[35][56:] = table[36][56:]
    if change == 'name':
        table[36][56] = 0
    if change == 'type':
        table[36][0] ^= 4
    if change == 'start':
        pack_into('<Q', table[36], 32, m.USER+1)
    if change == 'tail':
        pack_into('<Q', table[36], 40, m.LAST-1)
    overlay.update(m.tables(m.LU, m.NAMESPACE, table, True))
    expect(2)
    overlay.clear()
expect(0)
rng = random.Random(730)
bounds = [0, m.START, m.COUNT+m.START, m.DISK, 2**32, 2**64-1]
trials = [(b+d, n) for b in bounds for d in range(-3, 4)
          for n in [0, 1, 2, 32, m.COUNT, m.DISK, 2**32-1] if 0 <= b+d < 2**64]
trials.extend((rng.randrange(0, 2*m.DISK), rng.randrange(0, 2*m.COUNT))
              for _ in range(10000))
for block, count in trials:
    for write in (0, 1):
        value = U(0xdeadbeef)
        ok = lib.translate(block, count, write, c.byref(value))
        limit = m.START+m.COUNT if write else m.DISK
        wanted = count > 0 and block >= write*m.START and block+count <= limit
        m.check(ok == wanted and value.value == (block+m.WINDOW if ok else 0xdeadbeef),
                (block, count, write, value.value))
print(f'PASS {checks} layout cases, {2*len(trials)} translations, '
      f'{len(reads)} probe reads, 1 partition, 4096 B sectors')
