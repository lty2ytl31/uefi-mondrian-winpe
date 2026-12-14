#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
from struct import pack
import sys
from pack import files, probe
from winmock import Machine, configure, dest, stubs, symbol

work = Path(sys.argv[1])
app = work/'K60-Adreno730-ARM64.exe'
link = work/'portable/build/app.map'
original = {k.replace('/','\\'):v for k,v in files(work).items()}
configure(app,link,original,probe)
start = symbol('wmain')


class Portable(Machine):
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
            assert self.dirs == {dest, dest+'\\kernel', dest+'\\compat', dest+'\\d7vk',
                                 dest+'\\d7vk\\arm64', dest+'\\d7vk\\x86'}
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
    Portable(case).run(action,rc)
print('Eight ARM64 scenarios passed with simulated Win32 services and real decompression.')
