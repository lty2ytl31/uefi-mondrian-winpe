#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check linked ARM64 service templates and execute GOP callbacks."""
import runpy, struct
from pathlib import Path
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X30, UC_ARM64_REG_PC
if not __debug__:
    raise RuntimeError('Enable assertions')
env=runpy.run_path('scripts/test-winpe-ddr16.py')
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
def load(name):
    dll=next(root.rglob('DEBUG/'+name+'.dll'))
    a=env['Arm'](dll)
    pe=env['pefile'].PE(str(dll))
    a.write(env['BASE'],pe.get_memory_mapped_image(ImageBase=env['BASE']))
    return a
a=load('DxeCore')
def read(p,n=8):
    return int.from_bytes(a.read(p,n),'little')
for sym,size,empty in [('mBootServices',376,[0xa0]),('mEfiRuntimeServicesTableTemplate',136,[])]:
    p=a.addr[sym]
    assert read(p+12,4)==size
    missing=[i for i in range(24,size,8) if not read(p+i)]
    assert missing==empty,missing
    print('PASS',sym,'non-null', (size-24)//8-len(missing),'reserved',list(map(hex,missing)))
a=load('SimpleFbDxe')
gop,mode,info,length,result,dest=range(0x310000,0x316000,0x1000)
def call(name,*args):
    a.uc.reg_write(UC_ARM64_REG_X30,env['END'])
    a.run(a.addr[name],env['END'],*args)
    return a.arg(0)
def alloc(mu,pc,size,data):
    assert a.arg(0)==36
    mu.reg_write(UC_ARM64_REG_X0,0 if fail else dest)
    mu.reg_write(UC_ARM64_REG_PC,mu.reg_read(UC_ARM64_REG_X30))
p=a.addr['InternalAllocatePool']
a.uc.hook_add(uc.UC_HOOK_CODE,alloc,begin=p,end=p)
q='FrameBufferQueryMode'
s='FrameBufferSetMode'
err=1<<63
fail=False
for args in [(0,0,length,result),(gop,0,0,result),(gop,0,length,0)]:
    assert call(q,*args)==err+2
assert call(q,gop,0,length,result)==err+19
a.ptr(gop+24,mode)
a.ptr(mode,1)
assert call(q,gop,0,length,result)==err+19
a.ptr(mode+8,info)
payload=struct.pack('<9I',0,1440,3200,2,0xff0000,0xff00,255,0xff000000,1440)
a.write(info,payload)
assert call(q,gop,1,length,result)==err+2
assert call(s,gop,1)==err+3
assert call(s,gop,0)==err+7
base=0xb8000000
size=1440*3200*4
a.uc.mem_map(base,size+4096)
a.ptr(mode+24,base)
a.ptr(mode+32,size)
for off in (0,size-4,size): a.write(base+off,b'ABCD')
assert call(s,gop,0)==0
assert a.read(base,4)==bytes(4) and a.read(base+size-4,8)==bytes(4)+b'ABCD'
assert call(q,gop,0,length,result)==0
assert read(length)==36 and read(result)==dest and a.read(dest,36)==payload
fail=True
assert call(q,gop,0,length,result)==err+9
print('PASS GOP null arguments, missing mode/info, invalid mode, SetMode, complete masks, allocation failure')
