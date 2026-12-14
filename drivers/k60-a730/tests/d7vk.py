#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run exported D7VK machine code with simulated Windows calls, without a GPU."""
from pathlib import Path
from struct import pack, unpack
from uuid import UUID
import sys
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_ARCH_X86, UC_MODE_ARM, UC_MODE_32, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_SP, UC_ARM64_REG_LR, UC_ARM64_REG_PC
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP, UC_X86_REG_EIP

STOP, STUB, DATA, STACK = 0x1000000, 0x1010000, 0x1040000, 0x10f0000
SYSTEM = 0x44000000
SYSDIR = r'X:\Windows\System32'
DD7 = DATA+0x100
OUT = DATA+0x200
ERROR = 0x80004005
# src/ddraw/ddraw.def, v2.5. The ordinals are D7VK's, not WinPE's.
exports = ('AcquireDDThreadLock - CompleteCreateSysmemSurface D3DParseUnknownCommand '
           'DDGetAttachedSurfaceLcl DDInternalLock DDInternalUnlock DSoundHelp '
           'DirectDrawCreate DirectDrawCreateClipper DirectDrawCreateEx DirectDrawEnumerateA '
           'DirectDrawEnumerateExA DirectDrawEnumerateExW DirectDrawEnumerateW DllCanUnloadNow '
           'DllGetClassObject GetDDSurfaceLocal GetOLEThunkData GetSurfaceFromDC '
           'RegisterSpecialCase ReleaseDDThreadLock').split()
proxies = {'AcquireDDThreadLock':(), 'ReleaseDDThreadLock':(), 'DllCanUnloadNow':(),
           'DirectDrawCreate':(0,OUT,0), 'DirectDrawCreateEx':(0,OUT,DD7,0),
           'DirectDrawCreateClipper':(0,OUT,0)}
for enc in ('A','W'):
    proxies['DirectDrawEnumerate'+enc] = (0xabc,0xdef)
    proxies['DirectDrawEnumerateEx'+enc] = (0x123,0x456,1)


class Model:
    def __init__(self, root, arch, self_load=False):
        dll = root/arch/'ddraw.dll'
        self.arm = arch == 'arm64'
        self.self_load = self_load
        raw = dll.read_bytes()
        pe = pefile.PE(data=raw,fast_load=True)
        pe.parse_data_directories(directories=[0,1,13])
        assert pe.FILE_HEADER.Machine == (0xaa64 if self.arm else 0x14c)
        assert pe.FILE_HEADER.Characteristics & 0x2000
        self.base = pe.OPTIONAL_HEADER.ImageBase
        present = {s.name.decode():s.ordinal for s in pe.DIRECTORY_ENTRY_EXPORT.symbols if s.address}
        assert present == {n:i for i,n in enumerate(exports,1) if n!='-'}
        self.entry = {s.name.decode():self.base+s.address for s in pe.DIRECTORY_ENTRY_EXPORT.symbols if s.address}
        for name in (b'vulkan-1.dll', b'vkGetInstanceProcAddr', b'LoadLibraryExW', b'LoadLibraryExA'):
            assert name in raw
        assert b'ddraw_.dll' not in raw
        self.pc, self.sp, self.rv = ((UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0)
                                    if self.arm else (UC_X86_REG_EIP, UC_X86_REG_ESP, UC_X86_REG_EAX))
        u = self.u = Uc(UC_ARCH_ARM64, UC_MODE_ARM) if self.arm else Uc(UC_ARCH_X86, UC_MODE_32)
        u.mem_map(self.base, (pe.OPTIONAL_HEADER.SizeOfImage+4095)&~4095)
        u.mem_write(self.base,pe.get_memory_mapped_image())
        u.mem_map(STOP,0x100000)
        u.mem_write(DD7,UUID('15e65ec0-3b9c-11d2-b92f-00609797ea5b').bytes_le)
        self.stubs = {}
        for kind in ('DIRECTORY_ENTRY_IMPORT','DIRECTORY_ENTRY_DELAY_IMPORT'):
            for mod in getattr(pe,kind,[]):
                assert mod.dll.lower() not in (b'd3d9.dll',b'ddraw.dll',b'vulkan-1.dll',b'winevulkan.dll')
                for s in mod.imports:
                    address = self.stub(s.name.decode())
                    u.mem_write(s.address,pack('<Q' if self.arm else '<I',address))
        self.forward = {n:self.stub(n) for n in proxies}
        self.loads, self.dirs, self.frees = 0,0,0
        self.symbols, self.calls = [],[]
        u.hook_add(UC_HOOK_CODE,self.host,begin=STUB,end=STUB+0xffff)

    def stub(self,name):
        a = STUB+16*len(self.stubs)
        self.stubs[a] = name
        return a

    def host(self,u,addr,size,_):
        name = self.stubs[addr]
        def args(n):
            if self.arm: return tuple(u.reg_read(self.rv+i) for i in range(n))
            return unpack('<'+'I'*n,u.mem_read(u.reg_read(self.sp)+4,4*n))
        def ret(value,count):
            u.reg_write(self.rv,value)
            if self.arm:
                u.reg_write(self.pc,u.reg_read(UC_ARM64_REG_LR))
            else:
                pos = u.reg_read(self.sp)
                u.reg_write(self.sp,pos+4+count*4)
                u.reg_write(self.pc,unpack('<I',u.mem_read(pos,4))[0])
        if name == 'GetSystemDirectoryW':
            ptr,n = args(2)
            assert n == 260
            self.dirs += 1
            u.mem_write(ptr,(SYSDIR+'\0').encode('utf-16le'))
            ret(len(SYSDIR),2)
        elif name == 'LoadLibraryExW':
            ptr,handle,flags = args(3)
            path = (SYSDIR+'\\ddraw.dll\0').encode('utf-16le')
            assert u.mem_read(ptr,len(path)) == path and handle == 0 and flags == 0x800
            self.loads += 1
            ret(self.base if self.self_load else SYSTEM,3)
        elif name == 'FreeLibrary':
            assert self.self_load and args(1) == (self.base,)
            self.frees += 1
            # Stop before upstream's logger, which requires full CRT startup.
            u.emu_stop()
        elif name == 'GetProcAddress':
            mod,ptr = args(2)
            assert mod == SYSTEM and not self.self_load
            symbol = bytes(u.mem_read(ptr,64)).split(b'\0')[0].decode()
            self.symbols.append(symbol)
            ret(self.forward[symbol],2)
        elif name in proxies:
            expected = proxies[name]
            actual = args(len(expected))
            if name.startswith('DirectDrawCreate'):
                assert actual[0] == 0 and actual[1] and actual[2:] == expected[2:]
            else:
                assert actual == expected
            self.calls.append(name)
            ret(ERROR,len(expected))
        elif name in ('AcquireSRWLockExclusive','ReleaseSRWLockExclusive','WakeAllConditionVariable',
                      'EnterCriticalSection','LeaveCriticalSection'):
            ret(0,1)
        elif name == 'GetCurrentThreadId':
            ret(123,0)
        else:
            raise AssertionError('unexpected Win32 call: '+name)

    def call(self,name,*args):
        u = self.u
        if self.arm:
            u.reg_write(self.sp,STACK)
            u.reg_write(UC_ARM64_REG_LR,STOP)
            for i,a in enumerate(args): u.reg_write(self.rv+i,a)
        else:
            data = pack('<I'+'I'*len(args),STOP,*args)
            u.reg_write(self.sp,STACK-len(data))
            u.mem_write(STACK-len(data),data)
        u.emu_start(self.entry[name],STOP,count=50000)
        if self.self_load:
            assert self.frees == self.loads == 1 and not self.symbols
            return
        assert u.reg_read(self.pc) == STOP and u.reg_read(self.sp) == STACK, name
        return u.reg_read(self.rv)&0xffffffff

    def run(self):
        for name,args in [('DirectDrawCreate',(0,0,0)),('DirectDrawCreateEx',(0,0,0,0)),
                          ('DirectDrawCreateEx',(0,OUT,DATA,0)),('DirectDrawCreateClipper',(0,0,0))]:
            assert self.call(name,*args) == 0x80070057
        assert self.call('DllGetClassObject',0,0,0) == 0x80004003
        assert self.call('DllGetClassObject',DATA,DATA,OUT) == 0x80004002
        assert not self.loads
        for name,args in proxies.items():
            for i in range(2):
                assert self.call(name,*args) == ERROR, name
        assert self.dirs == self.loads == 1
        assert self.symbols == list(proxies)
        assert self.calls == [n for n in proxies for _ in range(2)]


if __name__ == '__main__':
    if not __debug__: sys.exit('assertions required')
    root = Path(sys.argv[1])/'artifacts/d7vk'
    for arch in ('arm64','x86'):
        Model(root,arch).run()
        Model(root,arch,True).call('DirectDrawEnumerateA',0,0)
        print(arch, '21 exports, 6 invalid calls, 10 proxies twice, self-load rejection OK')
    print('No CRT startup, Vulkan device creation, or rendering exercised.')
