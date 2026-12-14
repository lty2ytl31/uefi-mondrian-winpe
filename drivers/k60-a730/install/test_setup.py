#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the actual ARM64 installer, including its window procedure and worker."""
from pathlib import Path
from struct import pack, unpack
import sys
import zlib
sys.path.insert(0,str(Path(__file__).resolve().parent.parent/'portable'))
import winmock as w

work = Path(sys.argv[1])
j = work/'pe-install'
names = ('K60A730.inf','K60A730.cat','K60A730.sys','K60Test.cer')
payload = {name:(j/'package'/name).read_bytes() for name in names}
app = work/'K60-Adreno730-PE-Setup-ARM64.exe'
w.configure(app,j/'build/setup.map',payload)
assert w.exe.FILE_HEADER.Machine == 0xaa64 and w.exe.OPTIONAL_HEADER.Subsystem == 2
assert len(w.parts) == 4
for i,file in enumerate(names,101):
    part = w.parts[i]
    assert zlib.decompress(w.code[part.OffsetToData:part.OffsetToData+part.Size]) == payload[file]
assert not any(i.dll.lower() in (b'newdev.dll',b'crypt32.dll') for i in w.exe.DIRECTORY_ENTRY_IMPORT)

ID = r'ACPI\K60G0730\0'
SYS = r'X:\Windows\System32'
INTERFACE = r'\\?\acpi#k60g0730#0#mock'
CWD = r'X:\Temp\K60-000000010000000200000003'
NORMAL, READY = [(j/'checks'/(state+'.status')).read_bytes() for state in ('installed','candidate')]

class Setup(w.Machine):
    def __init__(self,mode):
        super().__init__(mode)
        self.reads = self.waits = 0
        self.active = mode == 'same'
        self.listing = r'ACPI\K60G0730X\0'+'\0'
        if mode != 'absent':
            self.listing += ID+'\0'
        if mode == 'duplicate':
            self.listing += ID+'2\0'
        self.listing += '\0'

    def win32(self,u,pc,size,ctx):
        name = self.calls[pc]
        a,b,c,d,e,f,g,h = [u.reg_read(w.X0+i) for i in range(8)]
        mode,ret = self.mode,0
        def store(addr,n):
            u.mem_write(addr,pack('<I',n))
        if name == 'RegOpenKeyExW':
            path = self.string(b)
            assert path.endswith(('\\MiniNT','\\WinPE')) and d == 1
            if mode in ('bydj','partial'):
                ret = 2 if (path.endswith('\\MiniNT') or
                            (mode == 'partial' and path.startswith('SOFTWARE'))) else 0
            else:
                ret = 2 if mode == 'desktop' else 0
        elif name == 'RegCloseKey':
            pass
        elif name == 'GetNativeSystemInfo':
            store(a,9 if mode == 'x64' else 12)
        elif name == 'CM_Get_Device_ID_List_SizeW':
            assert self.string(b)=='ACPI' and c == 0x101
            store(a,len(self.listing))
        elif name == 'CM_Get_Device_ID_ListW':
            assert c == len(self.listing)
            u.mem_write(b,self.listing.encode('utf-16le'))
        elif name == 'CM_Locate_DevNodeW':
            assert self.string(b) == ID
            store(a,9)
        elif name == 'CM_Get_DevNode_Status':
            assert c == 9
            blocked = self.launched and mode == 'signed-refused'
            store(a,8 if self.active else 0)
            store(b,52 if blocked else 0 if self.active else 28)
        elif name == 'CM_Get_DevNode_Registry_PropertyW':
            assert a == 9 and b == 5
            if self.active or mode == 'occupied':
                n = self.string(d,'Other' if mode == 'occupied' else 'K60A730')
                store(e,2*(n+1))
                store(c,1)
            else:
                ret = 0x25
        elif name == 'CM_Get_Device_Interface_ListW':
            assert self.string(b) == ID and not e
            if mode == 'no-interface':
                ret = 1
            else:
                self.string(c,INTERFACE)
        elif name == 'wcslen':
            ret = len(self.string(a))
        elif name == 'wcschr':
            text = self.string(a)
            ret = a+2*text.index(chr(b)) if chr(b) in text else 0
        elif name == 'GetSystemDirectoryW':
            ret = self.string(a,SYS)
        elif name == '__stdio_common_vswprintf' and self.string(d)!='%ls\\%ls' and 'K60-' not in self.string(d):
            fmt = self.string(d)
            args = unpack('<8Q',u.mem_read(f,64))
            if fmt == '"%ls" "%ls"':
                text = fmt.replace('%ls','%s') % tuple(self.string(x) for x in args[:2])
            elif 'GMU' in fmt:
                text = fmt.replace('%ls','%s') % (args[0],self.string(args[1]),*args[2:5],
                                                   self.string(args[5]),self.string(args[6]))
            elif '初始化失败' in fmt:
                text = fmt % args[:5]
            else:
                text = fmt.replace('%ls','%s') % (*args[:2],self.string(args[2]))
            ret = self.string(b,text)
        elif name == 'CreateProcessW':
            assert self.string(a) == SYS+'\\drvload.exe' and self.string(h) == SYS
            assert self.string(b) == '"'+self.string(a)+'" "'+CWD+'\\K60A730.inf"'
            assert not e and f == 0x8000000
            assert self.written == {CWD+'\\'+k:v for k,v in payload.items()}
            assert set(self.handles.values()) == set(self.written)
            self.launched += 1
            if mode == 'launch-fail':
                self.code = 193
            else:
                info = unpack('<Q',u.mem_read(u.reg_read(w.SP)+8,8))[0]
                u.mem_write(info,pack('<QQII',21,22,0,0))
                ret = 1
        elif name == 'GetExitCodeProcess':
            self.active = mode not in ('not-started','signed-refused','delayed')
            store(b,0xe0000247 if mode=='signed-refused' else 0)
            ret = 1
        elif name == 'Sleep':
            assert a == 250
            self.waits += 1
            if mode == 'delayed' and self.waits == 3:
                self.active = True
        elif name == 'CreateFileW' and self.string(a) == INTERFACE:
            assert b == 0x80000000 and e == 3
            ret = 66
            self.handles[66] = INTERFACE
        elif name == 'GetLastError' and mode=='no-status' and self.reads:
            ret=0
        elif name == 'DeviceIoControl' and b==0x2260c4:
            assert a==66 and not c and not d and f==2336 and self.reads==1
            self.reads+=1
            frame=bytearray((j/'checks/initialized.frame').read_bytes())
            if mode=='pixel-mismatch': frame[128]^=1
            if mode=='wrong-epoch': frame[16]^=1
            u.mem_write(e,bytes(frame))
            store(g,2335 if mode=='short-frame' else 2336)
            ret=int(mode!='frame-refused')
        elif name == 'DeviceIoControl':
            assert a == 66 and b == 0x2260c0 and not c and not d and f == 80
            self.reads += 1
            data = READY if mode == 'candidate' else NORMAL
            if mode in ('initialized','failed','false-fence','pixel-mismatch',
                        'wrong-epoch','short-frame','frame-refused'):
                # Exercise the UI independently of the owner simulation.
                fields = (5,0xc00000b5,8,8,12,0,0,0,0,0) if mode=='failed' else (
                    6,0,11,0,18,16,0,5,511,1)
                data = READY[:40]+pack('<10I',*fields)
                if '--power' in sys.argv[2:]:
                    key = 'failed' if mode=='failed' else 'initialized'
                    data = (j/'checks'/(key+'.status')).read_bytes()
                if mode == 'false-fence':
                    data = data[:-4]+bytes(4)
            u.mem_write(e,bytes(80) if mode=='invalid' else data)
            store(g,80)
            ret=int(mode!='no-status')
        else:
            return super().win32(u,pc,size,ctx)
        u.reg_write(w.X0,ret)

    def run(self,expected,launches):
        mode = self.mode
        args = ['setup.exe']
        if mode == 'verify':
            args += ['--verify']
        elif mode == 'extract':
            args += ['--extract',w.dest]
        argv = w.stubs+0x2000
        for i,value in enumerate(args):
            ptr = w.stubs+0x3000+i*1024
            self.string(ptr,value)
            self.u.mem_write(argv+8*i,pack('<Q',ptr))
        assert not self.call(w.symbol('wmain'),len(args),argv)
        if len(args) == 1:
            assert not self.launched
            assert self.call(self.dialog,101,0x110,0,0)
            assert self.call(self.dialog,101,0x111,20,0)
            assert not self.call(self.dialog,101,0x111,20,0)
            assert not self.call(*self.worker)
            assert len(self.messages) == 1
            hwnd,message,code,_ = self.messages[0]
            assert hwnd == 101 and message == 0x8007
            assert code == expected,(mode,hex(code),expected)
            assert self.call(self.dialog,*self.messages[0])
            text = self.text[21]
            assert ('已确认' in text) == (expected == 0)
            if not expected:
                assert self.reads == (2 if mode=='initialized' else 1) and '204 KiB' in text
                assert ('5F8' in text) == (mode not in ('candidate','failed','initialized'))
                assert ('板级服务' in text) == (mode == 'candidate')
                assert '暂无图形加速' in text
                assert ('未上电' in text) == (mode not in ('failed','initialized'))
                assert ('初始化失败' in text) == (mode == 'failed')
                assert ('离屏图像回读通过' in text) == (mode == 'initialized')
            if mode == 'signed-refused':
                assert '52' in text and '签名' in text
        assert self.launched == launches and not self.handles
        if mode == 'extract':
            assert self.written == {w.dest+'\\'+k:v for k,v in payload.items()}
        else:
            assert not self.written and not self.dirs
        if mode == 'verify':
            assert self.checked == 4
        print(mode,'OK',hex(expected),self.launched,'launches',self.reads,'reads')

cases = [
    ('bydj',0,1),('partial',10,0),
    ('verify',0,0),('extract',0,0),('desktop',10,0),('x64',10,0),('absent',1168,0),
    ('duplicate',52,0),('occupied',170,0),('same',0,0),('exists',183,0),('corrupt',23,0),
    ('full',112,0),('bad-read',23,0),('launch-fail',193,1),('signed-refused',0xe0000247,1),
    ('not-started',21,1),('invalid',13,1),('no-interface',21,1),('no-status',13,1),
    ('delayed',0,1),('installed',0,1),('candidate',0,1),
    ('initialized',0,1),('failed',0,1),('false-fence',13,1),
    ('pixel-mismatch',13,1),('wrong-epoch',13,1),('short-frame',13,1),('frame-refused',13,1)]
for mode,expected,count in cases:
    Setup(mode).run(expected,count)
print(len(cases),'ARM64 setup scenarios passed with simulated Win32 and PnP services.')
