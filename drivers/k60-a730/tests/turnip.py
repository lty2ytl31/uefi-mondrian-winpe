#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the pinned Turnip A7xx emitters under ARM64 Unicorn. No GPU driver."""
from pathlib import Path
from struct import pack,unpack
from hashlib import sha256
from ctypes import CDLL,c_float
import subprocess
import sys
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_S0 as S0
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_SP as SP
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_LR as LR

BASE = 0x4000000
CMD,DEV,PHYS,INFO,CS,STREAM,COLOR,STACK = [BASE+i*65536 for i in range(1,9)]
# Generated src/util/format/u_format_gen.h:40-128, VERTEX_START is an alias.
RGBA = 84
MATH = BASE+0x1000


def next_float(u,pc,size,fn):
    x,y = [unpack('<f',pack('<I',u.reg_read(S0+i)))[0] for i in (0,1)]
    u.reg_write(S0,unpack('<I',pack('<f',fn(x,y)))[0])
    u.reg_write(PC,u.reg_read(LR))


class Turnip:
    def __init__(self,path):
        u = self.u = Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        with pefile.PE(str(path),fast_load=True) as pe:
            assert pe.FILE_HEADER.Machine==0xaa64
            # Pin the executable layout, independent of linker timestamp.
            # Recheck private object offsets before accepting new code.
            code, = [s for s in pe.sections if s.Name.rstrip(b'\0')==b'.text']
            digest=sha256(code.get_data()).hexdigest()
            if digest not in {
                '271fe954abc13eb0d6f184cb477ddec2bb334f4790f54d8e8a8ca2f2d5787f8b',
                '958bc74b542cb659d58ba1c0e6b607eb61f6229499b47669338cd091f386c9f9',
                '6854c3042c36d9a703d55776c0762a3fa0a7e5686ab9f11be3e0aafca8fc30a0',
            }:
                print('SKIP private Turnip emitters, unverified code layout',digest,file=sys.stderr)
                sys.exit(77)
            u.mem_map(pe.OPTIONAL_HEADER.ImageBase,pe.OPTIONAL_HEADER.SizeOfImage)
            u.mem_write(pe.OPTIONAL_HEADER.ImageBase,pe.get_memory_mapped_image())
            pe.parse_data_directories(directories=[1])
            slot, = [i.address for mod in pe.DIRECTORY_ENTRY_IMPORT
                     for i in mod.imports if i.name==b'nextafterf']
            u.mem_write(slot,pack('<Q',MATH))
        u.mem_map(BASE,0x90000)
        # Preserve Turnip's actual float-to-unorm math, including the one CRT
        # function it calls. No other Windows import is serviced.
        fn = CDLL('libm.so.6').nextafterf
        fn.argtypes = (c_float,c_float)
        fn.restype = c_float
        u.hook_add(UC_HOOK_CODE,next_float,fn,begin=MATH,end=MATH)
        u.mem_write(CS+0x30,pack('<I',1))  # TU_CS_MODE_EXTERNAL, tu_cs.h:33-40
        # Synthetic recording objects. These offsets are specific to the pinned
        # DLL. No system API, device allocation, or user-provided packet stream.
        for addr,value in [(CMD+0x1798,DEV),(DEV+0x1a40,PHYS),(PHYS+0x2090,INFO)]:
            u.mem_write(addr,pack('<Q',value))
        symbols = subprocess.check_output(['llvm-nm','--demangle',path],text=True)
        self.methods = {}
        for name in ('r2d_setup_common<(chip)7>', 'r2d_clear_value', 'r2d_coords<(chip)7>',
                     'r2d_dst_buffer', 'r2d_run'):
            matches = [l for l in symbols.splitlines() if name+'(' in l and ' t ' in l]
            if len(matches)!=1: raise ValueError(name)
            self.methods[name.split('<')[0]] = int(matches[0].split()[0],16)

    def emit(self,method,*args):
        u = self.u
        # tu_cs.h:107-122. Fixed, empty non-growing buffer for one operation.
        u.mem_write(CS,pack('<4Q',STREAM,STREAM,STREAM+4096,STREAM+4096))
        u.reg_write(LR,BASE)
        u.reg_write(SP,STACK)
        for i,a in enumerate(args[:8]): u.reg_write(X+i,a)
        if len(args)>8: u.mem_write(STACK,pack('<Q',args[8]))
        try:
            u.emu_start(self.methods[method],BASE,count=50000)
        except Exception as exc:
            raise RuntimeError(f'{method} failed at {u.reg_read(PC):#x}') from exc
        assert u.reg_read(PC)==BASE and u.reg_read(SP)==STACK
        size = unpack('<Q',u.mem_read(CS+8,8))[0]-STREAM
        assert 0<size<=4096 and size%4==0
        return unpack('<%dI'%(size//4),u.mem_read(STREAM,size))

    def setup(self):
        return self.emit('r2d_setup_common',CMD,CS,RGBA,RGBA,1,0,1,0,0)

    def rect(self,x,y,w,h,rgba):
        self.u.mem_write(COLOR,pack('<4f',*(v/255 for v in rgba)))
        return (self.emit('r2d_clear_value',CMD,CS,RGBA,COLOR) +
                self.emit('r2d_coords',CMD,CS,x|(y<<32),0xffffffffffffffff,w|(h<<32)) +
                self.emit('r2d_dst_buffer',CS,RGBA,0x302100,128,RGBA) +
                self.emit('r2d_run',CMD,CS))


def compare(model,path):
    # Check every draw actually consumed by the simulated GPU, without using
    # the C emitter, C reference colors or the simulator's packet encoder.
    words = unpack('<540I',path.read_bytes())
    assert words[10:20] == model.setup()
    for i in range(32):
        block = words[20+i*16:36+i*16]
        x,y = block[6]&65535,block[6]>>16
        w,h = (block[7]&65535)-x+1,(block[7]>>16)-y+1
        assert 0<=x<x+w<=24 and 0<=y<y+h<=24
        assert block[:15] == model.rect(x,y,w,h,block[1:5]),i
        assert block[15]==0x70268000
    print('Turnip A7xx setup and 32 R2D operations match all 490 emitted words.')


if __name__=='__main__':
    if not __debug__: sys.exit('Assertions required')
    model = Turnip(Path(sys.argv[1]))
    if len(sys.argv)==3:
        compare(model,Path(sys.argv[2]))
    else:
        for group in (model.setup(), model.rect(2,3,11,12,(32,64,128,255))):
            print(' '.join('%08x'%n for n in group))
