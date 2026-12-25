#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the linked ARM64 exception entry with mock firmware console and serial."""
import runpy, struct, uuid
from pathlib import Path
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X30
if not __debug__:
    raise RuntimeError('Enable assertions')
emu=runpy.run_path('scripts/test-winpe-ddr16.py')
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
dll=next(root.rglob('DEBUG/ArmCpuDxe.dll'))
print("Synthetic contexts only. ESR/FAR/SCTLR are not device readings.")
for esr,expect in [
    (0x96000007,"TRANSLATION READ"),(0x96000007,"BYDJ"),(0x8600000f,'PERMISSION FETCH'),(0x96000045,'TRANSLATION WRITE'),
    (0x96000021,'ALIGNMENT READ'),(0x96000010,'EXTERNAL READ'),
    (0x88000000,'PC ALIGNMENT'),(0x98000000,'SP ALIGNMENT'),
    (0xf2000000,'BRK'),(0x82000006,'TRANSLATION FETCH'),
    (0x92000410,'(?)'),(0,'SYNCHRONOUS'),(0x9600000e,None)]:
    a=emu['Arm'](dll)
    pe=emu["pefile"].PE(str(dll))
    a.write(emu["BASE"],pe.get_memory_mapped_image(ImageBase=emu["BASE"]))
    st,con,emit,c=0x305000,0x306000,0x307000,0x308000
    a.ptr(a.addr['gST'],st)
    a.write(st,b'IBI SYST')
    a.ptr(st+96,0x309000)
    a.ptr(st+64,con if expect else 0)
    a.ptr(con+8,emit)
    for off,val in [(0x300,0xdd1e704c),(0x318,esr),(0x320,0x123456789),
                    (0xf8,0xdead0000),(0xf0,0x12341234),(0xe8,0x77777777)]:
        a.ptr(c+off,val)
    if esr==0x96000007:
        a.ptr(c+0x300,0xdd1e304c)
        a.ptr(c+0xf0,0xdd1dec98)
        a.ptr(c+0x320,0x70)
        a.write(st,b'IBI SYST')
        a.ptr(st+96,0x309000)
        a.ptr(st+104,4)
        a.ptr(st+112,0x30a000)
        for i,guid in enumerate(['8868e871-e4f1-11d3-bc22-0080c73c8881',
                                 'eb9d2d31-2d88-11d3-9a16-0090273fc14d',
                                 'f2fd1544-9794-4a2c-992e-e5bbcf20e394',
                                 '49152e77-1ada-4764-b7a2-7afefed95e8b']):
            a.write(0x30a000+24*i,uuid.UUID(guid).bytes_le+struct.pack('<Q',0x30b000))
        a.write(0x30b000,struct.pack('<IIQQ',0,1,0x30b010,0x30b020))
        a.write(0x30b020,struct.pack('<QQQ',1,0x30c000,0))
        for off,val in [(16,st),(24,1),(32,1),(64,0xdd1d0000),(72,0x20000)]:
            a.ptr(0x30c000+off,val)
    if esr in (0x96000045,0x96000007):
        page=0xdd1e3000 if esr==0x96000007 else 0xdd1e7000
        a.uc.mem_map(page,4096)
        a.write(page+0x44,struct.pack('<III',0,0,0xf9400023))
    if expect=='BYDJ':
        a.ptr(c,0xdd74f630)
        a.ptr(c+23*8,0xdd74f630)
        a.ptr(c+0x320,12)
        a.ptr(st+104,5)
        a.write(0x30a000+96,uuid.UUID('85d388ef-c958-4db2-8958-18cc45de7207').bytes_le+struct.pack('<Q',0x30d000))
        a.write(0x30d000,struct.pack('<4sIQQQIBBBB',b'K6B2',1552,1,0xdd74f630,0xdd74f680,512,1,1,1,0))
    screen=[]
    serial=[]
    def mock(mu,pc,size,unused):
        if pc==emit:
            assert a.arg(0)==con
            screen.append(a.read(a.arg(1),200).decode('utf-16le',errors='replace').split('\0')[0])
        else:
            serial.append(a.read(a.arg(0),a.arg(1)).decode())
        mu.reg_write(UC_ARM64_REG_X0,0)
        mu.reg_write(UC_ARM64_REG_PC,mu.reg_read(UC_ARM64_REG_X30))
    for pc in (emit,a.addr['SerialPortWrite']):
        a.uc.hook_add(uc.UC_HOOK_CODE,mock,begin=pc,end=pc)
    a.run(a.addr['CommonCExceptionHandler'],a.addr['CpuDeadLoop'],0,c)
    text=''.join(serial)
    if esr==0x96000007:
        print(text)
        if expect=='BYDJ':
            assert all(s in text for s in ['BIO COUNT 1','USB1 PART1 BOOT1','BS512 RET0','X23 DD74F630'])
            continue
        assert all(s in text for s in ['CFG 1D','IMAGE MASK 3','+1304C','+EC98','STok 1 DEV 1 PATH 1','F9400023','FAR 0000000000000070'])
        continue
    assert ''.join(screen)==(text if expect else '')
    assert all(s in text.upper() for s in (expect or 'PERMISSION READ',f'ESR {esr:08X}',
        'DD1E704C','123456789','DEAD0000','12341234','77777777','NX 00000000','SCTLR','HEAP'))
    print('PASS',hex(esr),expect or 'serial without ConOut')
