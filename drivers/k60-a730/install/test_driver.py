#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Execute the signed ARM64 driver's real PnP callbacks. WDF and hardware are mocks."""
from pathlib import Path
from struct import pack, unpack, iter_unpack
import sys
import pefile
import re
import hashlib
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X0, UC_ARM64_REG_LR as LR
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_SP as SP

if not __debug__:
    sys.exit("assertions required")
j = Path(sys.argv[1])/'pe-install'
b = j.parent/'bringup'
exe = pefile.PE(str(j/'package/K60A730.sys'))
assert not exe.OPTIONAL_HEADER.DllCharacteristics&0x8000, 'terminal server aware SYS'
opt = exe.OPTIONAL_HEADER
base = opt.ImageBase
assert opt.Subsystem == 1 and exe.FILE_HEADER.Machine == 0xaa64
assert opt.CheckSum == exe.generate_checksum() and opt.DATA_DIRECTORY[4].Size
assert all((s.Characteristics & 0xa0000000) != 0xa0000000 for s in exe.sections)
symbols = {name:int(addr,16) for name,addr in re.findall(
    r'^\s+\w+:\w+\s+(\w+)\s+([0-9a-f]{16})\s', (j/'build/driver.map').read_text(),re.M)}
assert symbols['FxDriverEntry'] == base+opt.AddressOfEntryPoint
assert exe.DIRECTORY_ENTRY_LOAD_CONFIG.struct.SecurityCookie == symbols['__security_cookie']
libs = {i.name.lower():i for p in (b/'pe',j/'pe') for i in p.rglob('*') if i.is_file()}
count = 0
for dll in exe.DIRECTORY_ENTRY_IMPORT:
    name = dll.dll.decode().lower()
    assert name in ('ntoskrnl.exe','cng.sys','wdfldr.sys','hal.dll')
    pe = pefile.PE(str(libs[name]),fast_load=True)
    assert pe.FILE_HEADER.Machine == 0xaa64
    pe.parse_data_directories(directories=[0])
    exports = {i.name for i in pe.DIRECTORY_ENTRY_EXPORT.symbols if i.address and not i.forwarder}
    if name == 'hal.dll':
        # BYDJ forwards the bounded clock stall to the ARM64 kernel.
        target = b'KeStallExecutionProcessor'
        assert [i.name for i in dll.imports] == [target]
        assert any(i.name == target and i.forwarder == b'ntoskrnl.' + target
                   for i in pe.DIRECTORY_ENTRY_EXPORT.symbols)
        kernel = pefile.PE(str(libs['ntoskrnl.exe']),fast_load=True)
        kernel.parse_data_directories(directories=[0])
        assert kernel.FILE_HEADER.Machine == 0xaa64
        exports = {i.name for i in kernel.DIRECTORY_ENTRY_EXPORT.symbols if i.address and not i.forwarder}
    for item in dll.imports:
        assert item.name in exports, (name,item.name)
        count += 1
print('ARM64 SYS, FxDriverEntry, GS cookie, W^X, native imports resolved:',count)
STOP, STUB, WDF, CONTEXT, RES, OUTPUT = [0x1000000+i*0x10000 for i in range(6)]
POOL = 0x1200000
IOCTL = (0x22 << 16) | (1 << 14) | (0x830 << 2)
ID = r'ACPI\K60G0730'
TABLE = (b/'checks/synthetic-oem7.bin').read_bytes()

class Device:
    def __init__(self, mode):
        self.mode, self.calls, self.alloc = mode, {}, {}
        self.hashes = 0
        self.u = u = Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        u.mem_map(base,opt.SizeOfImage)
        u.mem_write(base,bytes(exe.get_memory_mapped_image()))
        u.mem_map(STOP,0x400000)
        for dll in exe.DIRECTORY_ENTRY_IMPORT:
            for item in dll.imports:
                self.hook(item.address,item.name.decode())
        u.mem_write(symbols['WdfFunctions_01015'],pack('<Q',WDF))
        u.mem_write(symbols['WdfDriverGlobals'],pack('<Q',42))
        # WDK 1.15 wdffuncenum.h. Match indices independently of driver code.
        for i in (55,66,75,77,116,126,131,152,157,202,265,269,270,304,305):
            self.hook(WDF+8*i,i)
        u.hook_add(UC_HOOK_CODE,self.fn,begin=STUB,end=STUB+0x1000)
        legacy = mode == 'installed'
        data = (b/'checks/acpi'/('WinPeGpu.map' if legacy else 'GpuResources.map')).read_bytes()
        n,irq = unpack('<II',data[:8])
        if mode in ('native','native-short','native-alias'):
            data+=pack('<4Q',0x3de9000,4096,0x3de9000 if mode=='native-alias' else 0x3ded000,
                       2048 if mode=='native-short' else 4096)
            n+=2
        self.count = n + irq
        for i,(start,size) in enumerate(iter_unpack('<QQ',data[8:])):
            if mode == 'bad-base' and start == 0x3d00000:
                start += 4
            if mode == 'overbroad' and start == 0x3d00000:
                size += 4096
            u.mem_write(RES+32*i,pack('<BBHQI',3,2 if mode=='shared' else 1,0,start,size))
        for i in range(irq):
            u.mem_write(RES+32*(i+n),pack('<BBHII',2,1,int(mode == 'bad-irq'),0,
                332 if mode == 'wrong-gsi' else [332,336,337][i]))
        if mode == 'bad-image':
            where = symbols['img0']+1024
            u.mem_write(where,bytes([u.mem_read(where,1)[0]^1]))

    def hook(self,addr,name):
        pc = STUB+4*len(self.calls)
        self.calls[pc] = name
        self.u.mem_write(addr,pack('<Q',pc))
        self.u.mem_write(pc,pack('<I',0xd65f03c0))

    def fn(self,u,pc,sz,_):
        name = self.calls[pc]
        a,b,c,d,e,f,g = [u.reg_read(X0+i) for i in range(7)]
        mode = self.mode
        ret = 0
        if isinstance(name,int):
            assert a == 42
        if name == 116:
            assert pack('<Q',symbols['K60Add']) in u.mem_read(e,32)
        elif name == 126:
            assert c == 1 and d == 1024
            text = ('ACPI\\VEN_K60G&DEV_0730\0'+ID.lower()+('x' if mode=='wrong' else '')+'\0\0')
            raw = text.encode('utf-16le')
            u.mem_write(e,raw)
            u.mem_write(f,pack('<I',len(raw)))
        elif name == 55:
            for cb in ['K60Prepare','K60Release','K60D0Entry','K60D0Exit']:
                assert pack('<Q',symbols[cb]) in u.mem_read(c,128)
        elif name == 66:
            assert c == 0x22
        elif name == 75:
            u.mem_write(d,pack('<Q',123))
        elif name == 77:
            assert b == 123 and not d
        elif name == 131:
            assert mode in ('candidate','native') and b==123 and e==72 and f==2 and not g
            ret = 0xc00000bb
        elif name == 152:
            assert pack('<Q',symbols['K60Request']) in u.mem_read(c,96)
        elif name == 157:
            ret = 123
        elif name == 202:
            assert b == 123
            ret = CONTEXT
        elif name == 265:
            self.reply = (c & 0xffffffff,d)
        elif name == 270:
            assert c in (32,48,80,2336)
            u.mem_write(d,pack('<Q',OUTPUT))
        elif name == 304:
            ret = self.count
        elif name == 305:
            assert c < self.count
            ret = RES + 32*c
        elif name == 'BCryptHash':
            assert a == 0x41 and not b and not c and g == 32
            u.mem_write(f,hashlib.sha256(u.mem_read(d,e)).digest())
            self.hashes += 1
        elif name == 'RtlCompareMemory':
            ret = c if u.mem_read(a,c)==u.mem_read(b,c) else 0
        elif name == 'ExAllocatePool2':
            assert a == 64 and b < 0x40000 and c == 0x30333741
            if mode != ('pool2' if self.alloc else 'pool1'):
                ret = next(p for p in range(POOL,POOL+0x140000,0x40000) if p not in self.alloc)
                self.alloc[ret] = b
                u.mem_write(ret,bytes(b))
        elif name == 'ExFreePoolWithTag':
            assert b == 0x30333741 and a in self.alloc
            u.mem_write(a,b'\xcc'*self.alloc.pop(a))
        elif name == 'ExEnumerateSystemFirmwareTables':
            assert a == 0x41435049 and c == 2048
            data = b'OEM7'*{'installed':0,'duplicate':2}.get(mode,1)
            u.mem_write(b,data)
            u.mem_write(d,pack('<I',len(data)))
        elif name == 'ExGetSystemFirmwareTable':
            assert a == 0x41435049 and b == 0x374d454f and d == len(TABLE)
            payload = bytearray(TABLE)
            if mode == 'bad-table':
                payload[202] ^= 4
            u.mem_write(c,bytes(payload))
            u.mem_write(e,pack('<I',len(payload)))
        else:
            raise ValueError(name)
        u.reg_write(X0,ret)

    def call(self,key,*args):
        u = self.u
        u.reg_write(SP,STUB-0x100)
        u.reg_write(LR,STOP)
        for i,v in enumerate(args):
            u.reg_write(X0+i,v)
        u.emu_start(symbols[key],STOP,count=150000000)
        assert u.reg_read(PC)==STOP
        return u.reg_read(X0)&0xffffffff

    def test(self):
        mode = self.mode
        assert not self.call('DriverEntry',1,2)
        rc = self.call('K60Add',1,2)
        if mode == 'wrong':
            assert rc == 0xc000000e
            return
        assert not rc
        rc = self.call('K60Prepare',123,0 if mode=='no-raw' else 2,1)
        if mode in ('pool1','pool2','bad-image','bad-base','bad-irq','native-short'):
            expected = {'pool1':0xc000009a,'pool2':0xc000009a,'bad-image':0xc0000428}
            assert rc == expected.get(mode,0xc0000182),hex(rc)
        else:
            assert not rc and self.hashes == 6 and len(self.alloc) == 1
            assert not self.call('K60D0Entry',123,0)
            assert self.call('K60D0Entry',123,0) == 0xc0000184
            self.call('K60Request',10,11,80,0,IOCTL)
            assert self.reply == (0,80)
            data = bytes(self.u.mem_read(OUTPUT,80))
            fields = unpack('<20I',data)
            resources = (0x5f8,3,1) if mode == 'installed' else (0,7,3)
            assert fields[:8] == (0x07300003,0x07030002,*resources,0x1730158,0x40000007,208896), fields
            assert (fields[8]==0) == (fields[9]==1) == (mode not in ('installed','duplicate','bad-table'))
            assert fields[10] == {'candidate':3,'native':3,'duplicate':2,'bad-table':2}.get(mode,1), fields
            assert fields[11] and not any(fields[12:]) and len(self.alloc)==1
            if mode in ('installed','candidate'):
                print(mode,'missing',hex(fields[2]),'staged',fields[7],'HFI plan',fields[9])
                (j/'checks'/(mode+'.status')).write_bytes(data)
            self.call('K60Request',10,11,2336,0,IOCTL+4)
            assert self.reply == (0xc00000a3,0)
            for args in [(40,0,IOCTL),(80,4,IOCTL),(80,0,IOCTL+4),(2336,4,IOCTL+4)]:
                self.call('K60Request',10,11,*args)
                assert self.reply == (0xc0000010,0)
            assert not self.call('K60D0Exit',123,3)
        assert not self.call('K60Release',123,1) and not self.alloc
        self.call('K60Request',10,11,80,0,IOCTL)
        assert self.reply == (0xc00000a3,0)

cases = ('native','native-short','native-alias','installed','candidate','wrong','pool1','pool2','bad-image','bad-base','bad-irq',
         'duplicate','bad-table','no-raw','wrong-gsi','overbroad','shared')
if __name__ == '__main__':
    for case in cases:
        Device(case).test()
    print(len(cases),'ARM64 driver cases passed with simulated WDF, OS services and OEM7.')
