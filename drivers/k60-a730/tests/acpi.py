#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Cross-check the two static GPU templates using ACPICA and the ARM64 KMD."""
from pathlib import Path
import subprocess
import struct
import sys

if not __debug__: raise RuntimeError('requires assertions')
work = Path(sys.argv[1]).resolve()
here = Path(__file__).resolve().parents[1]
board = here.parents[1]/'Platforms/Xiaomi/mondrian'
out = work/'checks/acpi'
out.mkdir(parents=True,exist_ok=True)

def compile_table(path):
    prefix = out / path.stem
    subprocess.run(['iasl','-p',prefix,path],check=True,stdout=subprocess.DEVNULL)
    aml = prefix.with_suffix('.aml')
    data = aml.read_bytes()
    assert data[:4] == b'SSDT' and sum(data)%256 == 0
    return aml

def extract(aml):
    b = aml.read_bytes()
    # All four templates are literal ResourceTemplate objects with Memory32Fixed,
    # extended interrupts and an EndTag. Reject unexpected descriptor types.
    i = b.index(b'\x86\x09\x00\x01')
    ranges, irqs = [], []
    while b[i:i+2] != b'\x79\x00':
        if b[i:i+4] == b'\x86\x09\x00\x01':
            a,n = struct.unpack_from('<II',b,i+4)
            ranges.append((a,n))
            i += 12
        else:
            assert b[i:i+3] == b'\x89\x06\x00' and b[i+4] == 1
            if 'Gpu' in aml.name: assert b[i+3] == 1
            irqs.append(struct.unpack_from('<I',b,i+5)[0])
            i += 9
    return ranges, irqs

usb = compile_table(board/'WinPeUsb.asl')
ufs = compile_table(board/'WinPeUfs.asl')
old = compile_table(board/'WinPeGpu.asl')
new = compile_table(here/'acpi/GpuResources.asl')
assert extract(old)[1] == [332] and extract(new)[1] == [332,336,337]
assert len(extract(new)[0]) == 7
for gpu in [old,new]:
    ranges,irqs = [],[]
    for mod in [gpu,usb,ufs]:
        mem,ints = extract(mod)
        ranges += mem
        irqs += ints
    assert len(set(irqs)) == len(irqs)
    ordered = sorted(ranges)
    assert all(a+n <= b for (a,n),(b,m) in zip(ordered,ordered[1:]))
    tables = [usb,ufs,gpu]
    if len(sys.argv)>2: tables.insert(0,Path(sys.argv[2]).resolve())
    result = subprocess.run(['acpiexec','-b',
        'evaluate _SB.GPU0._HID; evaluate _SB.GPU0._CRS; evaluate _SB.USB0._CRS; evaluate _SB.UFS0._CRS',
        *tables],capture_output=True,text=True,check=True)
    log = result.stdout+result.stderr
    (out/(gpu.stem+'.log')).write_text(log)
    assert 'K60G0730' in log and log.count('[Buffer]') >= 3 and 'AE_' not in log
    mem,ints = extract(gpu)
    (out/(gpu.stem+'.map')).write_bytes(struct.pack('<II',len(mem),len(ints))+
        b''.join(struct.pack('<QQ',a,n) for a,n in mem))
    print(gpu.name,'ACPICA evaluation and non-overlap checks passed')
