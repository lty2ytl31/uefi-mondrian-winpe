#!/usr/bin/env python3
"""Audit the ACPI success branch captured by test-win11-wifi.py --phase2."""
from pathlib import Path
import re, struct, subprocess, sys

assert __debug__
out=Path(sys.argv[1]).resolve()
folder=out/'acpi'
def table(name,sig):
    b=(folder/(name+'.aml')).read_bytes()
    assert b[:4]==sig and struct.unpack_from('<I',b,4)[0]==len(b) and sum(b)%256==0
    return b
bus1='--bus1' in sys.argv
ep_iort='--ep-iort' in sys.argv
assert not ep_iort or (bus1 and '--no-iort' not in sys.argv)
no_iort=(bus1 and not ep_iort) or '--no-iort' in sys.argv
first=int(bus1)
mc=table('MCFG',b'MCFG')
assert len(mc)==60 and struct.unpack_from('<QQHBBI',mc,36)==(0,0x60000000,0,first,1,0)
if no_iort:
    assert not (folder/'IORT.aml').exists()
    print('PASS no IORT published, MADT ITS retained')
else:
    i=table('IORT',b'IORT')
    assert i[8]==0 and len(i)==(128 if bus1 else 148) and struct.unpack_from('<3I',i,36)==(2,48,0)
    assert struct.unpack_from('<BH5x4I',i,48)==(0,24,0,0,1,0)
    assert struct.unpack_from('<BH5xII',i,72)==((2,56,1,36) if bus1 else (2,76,2,36))
    assert struct.unpack_from('<III',i,96)==(0,0,32)
    def valid_its_contract(b,cca):
        # DEN 0049E.f Tables 7-8. Our only output is ITS, not an OS-owned
        # SMMU. No claim of native WB-ISH DMA without board validation.
        declared,hints,reserved,flags=struct.unpack_from('<IBHB',b,88)
        if declared!=cca or declared not in (0,1) or hints or reserved or flags&~3:return False
        cpm,dacs=flags&1,(flags>>1)&1
        if declared and not cpm:return False
        if cpm and not dacs:return False
        return (declared,flags)==(0,0)
    assert valid_its_contract(i,0)
    for declared,flags,cca in [(1,0,1),(1,1,1),(0,0,1),(1,0,0),(0,1,0),(0,8,0)]:
        bad=bytearray(i)
        bad[88],bad[95]=declared,flags
        bad[9]=(bad[9]-sum(bad))&255
        assert not sum(bad)%256 and not valid_its_contract(bad,cca)
    print('PASS reject b25a CCA=1 CPM=0, SMMU-dependent contract and _CCA mismatch')
    def mapping_ok(data):
        return (len(data)==108+20*(2-first) and not sum(data)%256 and
            data[51]==0 and data[75]==1 and data[52:64]==bytes(12) and
            data[76:80]==bytes(4) and data[96:108]==bytes(8)+bytes([32,0,0,0]) and
            list(struct.iter_unpack('<IIIII',data[108:]))==
            [(0,0,0x5980,48,0),(256,0,0x5981,48,0)][first:])
    assert mapping_ok(i)
    if bus1:
        for offset in (51,52,75,76,96,100,104,108,112,116,120,124):
            bad=bytearray(i)
            bad[offset]^=1
            bad[9]=(bad[9]-sum(bad))&255
            assert not mapping_ok(bad)
        print('PASS 128-byte IORT, 2 nodes, segment 0 RID 0100 only -> ITS 0 DeviceID 5981, 12 corruptions rejected')
ma=table('APIC',b'APIC')
msi16='--msi16' in sys.argv
assert not msi16 or (bus1 and no_iort)
frame=struct.pack('<BBHIQIHH',13,24,0,0,0x17110000,1,16,800) if msi16 else b''
assert len(ma)==728+len(frame) and ma[728:]==frame
assert struct.unpack_from('<BB2xIQ',ma,708)==(15,20,0,0x17140000)
if msi16:print('PASS one GIC MSI frame 0, 0x17110000, override 1, INTIDs 800..815')
print('PASS MCFG segment 0 buses',first,'..1, MADT ITS 0')
aml=table('PCI0',b'SSDT')
mem=[(0x1c00000,0x3000),(0x1c06000,0x2000),(0x60000000,0x200000),(0x60200000,0x100000)]
assert b''.join(struct.pack('<BHBII',134,9,1,x,n) for x,n in mem)+b'\x79\x00' in aml
assert struct.unpack_from('<I',aml,24)[0]==1+first
bus=struct.pack('<BHBBB5H',0x88,13,2,12,0,0,first,1,0,2-first)
bar=bytes.fromhex('871700000c010000000000003060ffffff63000000000000d0037900')
assert aml.count(bus+bar)==1
def ecam(b,d,f,o,width):
    if not (first<=b<=1 and 0<=d<32 and 0<=f<8 and width in (1,2,4) and
            0<=o<=4096-width and o%width==0):return None
    return struct.unpack_from('<Q',mc,44)[0]+(b<<20)+(d<<15)+(f<<12)+o
assert ecam(1,0,0,0,4)==0x60100000
for width in (1,2,4):
    for off in (0,4,0x10,0x14,0x3c,0x100,0x710,0x8bc,0xf20,4096-width):
        assert ecam(0,0,0,off,width)==(None if bus1 else 0x60000000+off)
        assert ecam(1,0,0,off,width)==0x60100000+off
    assert ecam(1,31,7,4096-width,width)==0x60200000-width
    assert ecam(2,0,0,0,width)==ecam(1,0,0,4096,width)==None
assert ecam(1,0,0,1,2)==ecam(1,0,0,2,4)==None
print('PASS ECAM address model (not hardware transactions), DBI exposed:',not bus1)
regions=sorted(mem+[(0x60300000,0x3d00000),(0xa600000,0x8000),(0x1d84000,0x15000),
    (0xf110000,0x6000),(0xf147000,4096),(0x17a20000,8192)]+[
    struct.unpack_from('<QQ',table('SRAT',b'SRAT'),o+8) for o in range(204,804,40)])
assert all(x+n<=y for (x,n),(y,_) in zip(regions,regions[1:]))
print('PASS WRC0 and PCI0 _CRS, 61 MiB MEM32, no overlaps with DDR, UFS, touch and USB')
files=sorted(p.name for p in folder.glob('*.aml') if p.name!='WRC0.aml' and p.read_bytes()[:4] in (b'DSDT',b'SSDT'))
cmd=';'.join('evaluate \\_SB.PCI0._'+k for k in 'HID CID UID SEG BBN STA CCA PSC CRS PRT'.split())
osc=r';evaluate \_SB.PCI0._OSC (5B 4D DB 33 F7 1F 1C 40 96 57 74 41 C0 3D D7 66) 1 3 '
cmd+=osc+'(01 00 00 00 00 00 00 00 1F 00 00 00)'+osc+'(00 00 00 00 00 00 00 00 10 00 00 00)'+osc+'(00)'
log=subprocess.check_output(['acpiexec','-b',cmd,*files],cwd=folder,stderr=subprocess.STDOUT,text=True)
(out/'checks/bridge-acpi.log').write_text(log)
assert 'ACPI Error' not in log and 'failed' not in log.lower() and 'No outstanding allocations' in log
assert log.count('returned object')==13
def integer(name):
    return int(re.search(r'PCI0\._'+name+r' returned object [^\n]+\n\s+\[Integer\] = ([0-9A-F]+)',log)[1],16)
assert integer('CCA')==0
if not no_iort:assert valid_its_contract(i,integer('CCA'))
assert (integer('STA'),integer('SEG'),integer('BBN'),integer('PSC'))==(15,0,first,0)
print('PASS PCI0._CCA=0, _BBN and _CRS match MCFG')
assert ' '.join(f'{x:02X}' for x in bus) in log
assert '00000000080AD041' in log and '00000000030AD041' in log
assert re.findall('00000000000000B[5-8]',log)==['00000000000000B'+str(n) for n in range(5,9)]
assert all(s in log for s in ('11 00 00 00 00 00 00 00 10 00 00 00','00 00 00 00 00 00 00 00 10 00 00 00','02 00 00 00'))
print('PASS acpiexec PCI0 HID/CID, _PRT 181..184, _OSC query, commit and truncated buffer')
