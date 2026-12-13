#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Execute the packaged ARM64 task code and linked zlib under Unicorn.
Simulate Win32, CNG, filesystem, CRT and child process calls, without running a probe.
"""
import hashlib
import re
from pathlib import Path
from struct import pack, unpack
import sys
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X0, UC_ARM64_REG_LR as LR
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_SP as SP
from pack import files, probe

if not __debug__:
    sys.exit("assertions must be enabled")
work = Path(sys.argv[1])
app = work/'K60-Adreno730-ARM64.exe'
link = (work/'portable/build/app.map').read_text()
original = {k.replace('/','\\'):v for k,v in files(work).items()}
exe = pefile.PE(str(app),fast_load=True)
exe.parse_data_directories(directories=[1,2])
base = exe.OPTIONAL_HEADER.ImageBase
code = exe.get_memory_mapped_image()
resource = next(r for r in exe.DIRECTORY_ENTRY_RESOURCE.entries if r.id == 10)
parts = {i.id:i.directory.entries[0].data.struct for i in resource.directory.entries}
def symbol(name):
    return base+int(re.search(r'^([0-9a-f]+)\s+\w+\s+0\s+'+name+'$',link,re.M)[1],16)


start = symbol("wmain")
stack, stop, stubs, buf, heap = 0x1080000,0x10f0000,0x1100000,0x2000000,0x4000000
dest = 'D:\\文件 目录\\K60-A730'


class Machine:
    def __init__(self,mode):
        self.mode = mode
        self.messages = []
        self.text = {}
        u = self.u = Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        u.mem_map(base,exe.OPTIONAL_HEADER.SizeOfImage)
        u.mem_write(base,bytes(code))
        u.mem_map(0x1000000,0x200000)
        u.mem_map(buf,0x1000000)
        u.mem_map(heap,0x1000000)
        self.pos = heap
        self.calls, self.handles, self.written = {}, {}, {}
        self.dirs = set()
        self.code = self.checked = self.launched = 0
        self.ids = []
        for dll in exe.DIRECTORY_ENTRY_IMPORT:
            for f in dll.imports:
                where = stubs+4*len(self.calls)
                self.calls[where] = f.name.decode()
                u.mem_write(f.address,pack('<Q',where))
                u.mem_write(where,pack('<I',0xd65f03c0))
        u.hook_add(UC_HOOK_CODE,self.win32,begin=stubs,end=stubs+4096)
        if mode == 'corrupt':
            u.mem_write(base+parts[101].OffsetToData,b'\0\0')
        self.string(stubs+0x4000,dest)

    def string(self,addr,s=None):
        if s is None:
            raw = bytes(self.u.mem_read(addr,768))
            end = next(i for i in range(0,len(raw),2) if raw[i:i+2] == b'\0\0')
            return raw[:end].decode('utf-16le')
        self.u.mem_write(addr,(s+'\0').encode('utf-16le'))
        return len(s)

    def win32(self,u,pc,size,_):
        name = self.calls[pc]
        a,b,c,d,e,f,g,h = [u.reg_read(X0+i) for i in range(8)]
        ret = 1
        if name == 'SetDefaultDllDirectories':
            assert a == 0x800
        elif name == 'lstrcmpiW':
            ret = int(self.string(a).lower() != self.string(b).lower())
        elif name == 'GetModuleHandleW':
            ret = base
        elif name == 'GetModuleFileNameW':
            ret = self.string(b,dest+'\\portable.exe')
        elif name == 'DialogBoxParamW':
            assert a == base and b == 10 and not c and d == symbol('dialog')
            self.dialog = d
            ret = 0
        elif name == 'wcsrchr':
            ret = a+2*self.string(a).rindex(chr(b))
        elif name == 'GetDlgItem':
            ret = b
        elif name in ('SendMessageW','GetObjectW'):
            ret = 0
        elif name in ('LoadIconW','EnableWindow','SetFocus'):
            pass
        elif name == 'SetDlgItemTextW':
            self.text[b] = self.string(c)
        elif name == 'GetDlgItemTextW':
            ret = self.string(c,self.text[b])
        elif name == 'CreateThread':
            assert c == symbol('worker')
            self.worker = c,d
            ret = 23
        elif name == 'PostMessageW':
            self.messages.append((a,b,c,d))
        elif name == 'GetProcessHeap':
            ret = 123
        elif name == 'HeapAlloc':
            assert a == 123 and 0 < c <= 0x1000000
            ret = buf
        elif name == 'malloc':
            ret = self.pos
            self.pos += (a+15)&~15
            assert self.pos < heap+0x1000000
        elif name in ('HeapFree','free','FlushFileBuffers'):
            pass
        elif name == 'memcpy':
            u.mem_write(a,bytes(u.mem_read(b,c)))
            ret = a
        elif name == 'memset':
            u.mem_write(a,bytes([b&255])*c)
            ret = a
        elif name == 'FindResourceW':
            assert not a and c == 10 and b in parts
            self.ids.append(b)
            ret = b
        elif name == 'SizeofResource':
            ret = parts[b].Size
        elif name == 'LoadResource':
            ret = base+parts[b].OffsetToData
        elif name == 'LockResource':
            ret = a
        elif name == 'BCryptHash':
            assert a == 0x41 and not b and not c and g == 32
            u.mem_write(f,hashlib.sha256(u.mem_read(d,e)).digest())
            self.checked += 1
            ret = 0
        elif name == 'BCryptGenRandom':
            assert not a and c == 12 and d == 2
            u.mem_write(b,pack('<III',1,2,3))
            ret = 0
        elif name == 'GetTempPathW':
            ret = self.string(b,'X:\\Temp\\')
        elif name == 'GetFullPathNameW':
            assert self.string(a) == dest
            ret = self.string(c,dest)
        elif name == '__stdio_common_vswprintf':
            fmt = self.string(d)
            args = unpack('<4Q',u.mem_read(f,32))
            if fmt == '%ls\\%ls':
                text = self.string(args[0])+'\\'+self.string(args[1])
            else:
                assert fmt == '%lsK60-%08lX%08lX%08lX'
                text = self.string(args[0]) + 'K60-' + ''.join(f'{v&0xffffffff:08X}' for v in args[1:])
            assert len(text)<c
            ret = self.string(b,text)
        elif name == 'CreateDirectoryW':
            target = self.string(a)
            assert target not in self.dirs
            if self.mode == 'exists':
                self.code,ret = 183,0
            else:
                self.dirs.add(target)
        elif name == 'CreateFileW':
            path = self.string(a)
            assert path.rsplit('\\',1)[0] in self.dirs
            if e == 1:
                assert not c and b == 0x40000000 and path not in self.written
                self.written[path] = b''
            else:
                assert e == 3 and b == 0x80000000 and c == 1 and path in self.written
            ret = 101+len(self.handles)
            assert ret not in self.handles
            self.handles[ret] = path
        elif name == 'WriteFile':
            value = bytes(u.mem_read(b,c))
            self.written[self.handles[a]] = value
            u.mem_write(d,pack('<I',c))
            if self.mode == 'full':
                self.code,ret = 112,0
        elif name == 'GetFileSizeEx':
            u.mem_write(b,pack('<Q',len(self.written[self.handles[a]])))
        elif name == 'ReadFile':
            data = self.written[self.handles[a]]
            assert c == len(data)
            if self.mode == 'bad-read':
                data = bytes([data[0]^1])+data[1:]
            u.mem_write(b,data)
            u.mem_write(d,pack('<I',c))
        elif name == 'CloseHandle':
            if a not in (21,22,23):
                del self.handles[a]
        elif name == 'DeleteFileW':
            assert self.string(a) not in self.handles.values()
            del self.written[self.string(a)]
        elif name == 'RemoveDirectoryW':
            path = self.string(a)
            assert not any(k.startswith(path+'\\') for k in self.written.keys() | self.dirs)
            self.dirs.remove(path)
        elif name == 'CreateProcessW':
            directory = self.string(h)
            assert directory == 'X:\\Temp\\K60-000000010000000200000003'
            assert self.string(a) == directory+'\\'+probe[0] and not b and not e and not f
            assert self.written == {directory+'\\'+k:original[k] for k in probe}
            assert set(self.handles.values()) == set(self.written)
            self.launched += 1
            if self.mode == 'launch-fail':
                self.code,ret = 193,0
            else:
                info = unpack('<Q',u.mem_read(u.reg_read(SP)+8,8))[0]
                u.mem_write(info,pack('<QQII',21,22,0,0))
        elif name == 'WaitForSingleObject':
            assert a == 21
            ret = 0
        elif name == 'GetExitCodeProcess':
            u.mem_write(b,pack('<I',0))
        elif name == 'GetLastError':
            ret = self.code
        else:
            raise RuntimeError(name)
        u.reg_write(X0,ret)

    def call(self,address,*args):
        u = self.u
        u.reg_write(SP,stack)
        u.reg_write(LR,stop)
        for i,v in enumerate(args):
            u.reg_write(X0+i,v)
        u.emu_start(address,stop,timeout=180000000)
        assert u.reg_read(PC)==stop
        return u.reg_read(X0)&0xffffffff

    def run(self,action,expected):
        args = ['portable.exe'] + [['--verify'],['--extract',dest],[]][action]
        argv = stubs+0x2000
        for i,value in enumerate(args):
            ptr = stubs+0x3000+i*1024
            self.string(ptr,value)
            self.u.mem_write(argv+8*i,pack('<Q',ptr))
        result = self.call(start,len(args),argv)
        if action == 2:
            assert not result
            assert self.call(self.dialog,101,0x110,0,0) == 1   # WM_INITDIALOG
            assert self.text[13] == dest+'\\K60-A730'
            assert self.call(self.dialog,101,0x111,14,0) == 1  # detector button
            assert not self.call(*self.worker)
            assert len(self.messages) == 4
            hwnd,message,task,result = self.messages[-1]
            assert (hwnd,message,task) == (101,0x8001,action)
            if not result:
                assert self.call(self.dialog,*self.messages[-1]) == 1
                assert '清理' in self.text[16]
        assert result == expected,hex(result)
        assert not self.handles
        if action == 1 and not expected:
            assert self.written == {dest+'\\'+k:v for k,v in original.items()}
            assert self.dirs == {dest, dest+'\\kernel',dest+'\\compat'}
            assert self.checked == 2*len(original)
        else:
            assert not self.written and not self.dirs
        if action == 0 and not expected:
            assert self.checked == len(original)
        if self.mode == 'exists':
            assert not self.ids
        if action == 2:
            assert self.launched == 1 and self.ids == [101,102] and self.checked == 4
        print(self.mode,'OK',expected,'verified hashes',self.checked,flush=True)


for case,action,rc in [('exists',1,183),('corrupt',1,23),('full',1,112),('bad-read',1,23),
                       ('probe',2,0),('launch-fail',2,193),('export',1,0),('verify',0,0)]:
    Machine(case).run(action,rc)
print('Eight ARM64 scenarios passed with simulated Win32 services and real decompression.')
