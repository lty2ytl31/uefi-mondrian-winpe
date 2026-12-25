#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Cross-check QEMU UFS traces, changed clusters and untouched decoy LUs."""
import collections
import hashlib
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import layout as m

FIRST = m.WINDOW + m.START
END = FIRST + m.COUNT
# Raw device reads allowed *before* either disk view is published.
PROBE = [(1, 1), (m.LU-1, 1), (2, 2), (m.LAST+1, 2),
         (m.WINDOW-1, 1), (m.WINDOW, 1), (m.WINDOW+1, 1),
         (m.WINDOW+m.DISK-1, 1), (m.WINDOW+2, 4), (m.WINDOW+m.DISK-5, 4),
         (FIRST, 1), (m.USER+1, 1), (m.USER+m.BOOT-1, 1),
         (m.USER+2, 4), (m.USER+m.BOOT-5, 4), (m.USER+m.GAP, 1)]


def check_trace(folder):
    lines = m.regular(folder/'scsi.log').read_text().splitlines()
    block = set()
    for line in lines:
        if line.startswith('blk_co_preadv '):
            t = line.split()
            if int(t[6]) == (m.LU-1)*m.BS:
                block.add(t[2])
    m.check(len(block) == 1, 'missing or ambiguous UFS backend')
    backend = block.pop()
    cmds = collections.Counter()
    starts = []
    reads = [[], [], []]
    writes = []
    ie = False
    phase = 0
    pending = None
    for line in lines:
        t = line.split()
        if not t:
            continue
        m.check(not t[0].startswith('ufs_err'), line)
        if t[0] == 'ufs_mmio_write':
            reg, val = int(t[2], 16), int(t[4], 16)
            if reg == 0x60:
                starts.append(val)
                if val:
                    phase += 1
                    m.check(phase <= 2, starts)
            if reg == 0x24:
                ie = val != 0
                if ie:
                    m.check(phase == 2 and reads[2] == PROBE, 'invalid Windows claim')
        if t[0] == 'ufs_exec_scsi_cmd':
            m.check(t[2] == '0,' and t[4] == '0x0,', line)
            op = int(t[6], 16)
            m.check(pending is None and op in (0, 0x25, 0x28, 0x2a, 0x35), line)
            cmds[op] += 1
            if op in (0x28, 0x2a):
                pending = op
            if op in (0x35, 0x2a):
                m.check(phase == 2 and ie, 'write/flush before claim')
        if t[0] not in ('blk_co_preadv', 'blk_co_pwritev') or t[2] != backend:
            continue
        pos, length = int(t[6]), int(t[8])
        if not phase and not pos and length == 512 and t[0] == 'blk_co_preadv':
            continue  # QEMU opens each raw backend before the guest runs.
        m.check(not pos % m.BS and not length % m.BS and 0 < length <= 131072, line)
        lo, hi = pos//m.BS, (pos+length)//m.BS
        if t[0] == 'blk_co_pwritev':
            m.check(pending == 0x2a and FIRST <= lo < hi <= END, line)
            writes.append((lo, hi))
        else:
            m.check(pending == 0x28, line)
            if len(reads[phase]) >= len(PROBE):
                inside = m.WINDOW <= lo < hi <= m.WINDOW+m.DISK
                esp = phase == 1 and m.USER <= lo < hi <= m.USER+m.BOOT
                m.check(inside or esp, line)
            reads[phase].append((lo, hi-lo))
        pending = None
    m.check(not pending and starts == [1, 0, 1, 0] and not ie, starts)
    m.check(all(r[:len(PROBE)] == PROBE for r in reads[1:]), 'validation reads')
    m.check(len(reads[1])+len(reads[2]) == cmds[0x28] and
            len(writes) == cmds[0x2a] > 0 and cmds[0x35], 'missing backend operations')
    print(f'PASS {folder.name} UEFI reads={len(reads[1])}, Windows probe={len(PROBE)}, '
          f'published reads={len(reads[2])-len(PROBE)}, writes={len(writes)}, '
          f'flushes={cmds[0x35]}, LUN=0')
    print(f'  written LBA min={min(a for a,b in writes)}, max={max(b for a,b in writes)-1}, '
          f'allowed [{FIRST},{END}), bytes={sum(b-a for a,b in writes)*m.BS}')


def audit(folder):
    m.check(not (folder/'pid').exists() and not (folder/'m').exists(), 'VM still running')
    check_trace(folder)
    cow = m.regular(folder/'cow')
    subprocess.run(['qemu-img', 'check', '-q', '-f', 'qcow2', cow], check=True)
    entries = json.loads(subprocess.check_output(
        ['qemu-img', 'map', '-f', 'qcow2', '--output=json', cow]))
    dirty = 0
    for item in entries:
        if item['depth'] or not item['present']:
            continue
        start, length = item['start'], item['length']
        m.check(FIRST*m.BS <= start < start+length <= END*m.BS, item)
        dirty += length
    m.check(dirty, 'no changes recorded')
    before = dict(row.split()[::-1] for row in
                  m.regular(folder/'initial.sha256').read_text().splitlines())
    for lun, mb in enumerate([16, 16, 32, 2788, 32], 1):
        name = f'lun{lun}.img'
        with m.regular(folder/name, mb*1048576).open('rb') as f:
            m.check(hashlib.file_digest(f, 'sha256').hexdigest() == before[name], name)
    print(f'  PASS changed clusters={dirty} bytes, 5 decoy hashes unchanged')


if __name__ == '__main__':
    for arg in sys.argv[1:]:
        audit(Path(arg))
