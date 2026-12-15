# SPDX-License-Identifier: GPL-2.0-only
"""WDK 28000 callbacks and CP_MEMCPY model. No physical mappings."""
import sys, struct, pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0 as X
pe=pefile.PE(sys.argv[1])
base=pe.OPTIONAL_HEADER.ImageBase
fn={s.name.decode():base+s.address for s in pe.DIRECTORY_ENTRY_EXPORT.symbols}
u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
u.mem_map(base,65536)
u.mem_write(base,pe.get_memory_mapped_image())
u.mem_map(0x10000,0x30000)
def put(a,fmt,*v): u.mem_write(a,struct.pack('<'+fmt,*v))
def call(name,*args):
    for i,a in enumerate(args): u.reg_write(X+i,a)
    u.reg_write(UC_ARM64_REG_SP,0x40000)
    u.reg_write(UC_ARM64_REG_LR,0x20000)
    u.emu_start(fn['A730Post'+name],0x20000,count=1000000)
    assert u.reg_read(UC_ARM64_REG_PC)==0x20000
    return u.reg_read(X)&0xffffffff

post,dx,p,c,rect=0x10000,0x11000,0x12000,0x13000,0x14000
src,up,dst=0x21000,0x24000,0x28000
events=[]
fail=False
def cb(cpu,addr,size,data):
    a,b,n=[u.reg_read(X+i) for i in range(3)]
    events.append(addr)
    if addr==0x18000:
        put(b,'IIIIQII',width,3200,5760,21,pa,0,0)
    elif addr==0x18004:
        assert b==pa and n==5760*3200
        put(u.reg_read(X+6),'Q',dst)
    elif addr==0x18008:
        assert b==dst
    else:
        assert addr==0x1800c and 0<n<=192 and n%6==0
        for op,count,r,rh,w,wh in struct.iter_unpack('<6I',u.mem_read(b,n*4)):
            assert op==0x70758005 and not (rh or wh)
            off=r-0x100000
            assert off==w-0x200000 and 0<=off and off+4*count<=span
            if not fail: u.mem_write(dst+off,bytes(u.mem_read(up+off,count*4)))
    u.reg_write(X,0xc0000001 if fail else 0)
u.mem_write(0x18000,struct.pack('<I',0xd65f03c0)*4)
u.hook_add(UC_HOOK_CODE,cb,begin=0x18000,end=0x1800c)
for off,addr in [(216,0x18000),(40,0x18004),(80,0x18008)]:put(dx+off,'Q',addr)
for width,pa in [(0,0xb8000000),(1440,0xbaa00000),(1440,0xb8000001)]:
    assert call('Acquire',post,dx)!=0 and events.pop()==0x18000 and not events
width,pa=1440,0xb8000000
assert call('Acquire',post,dx)==0 and events==[0x18000,0x18004]
assert call('Acquire',post,dx)!=0
fail=True
assert call('Release',post,rect)!=0
fail=False
assert call('Release',post,rect)==0 and call('Release',post,rect)!=0
for rot in range(1,5):
    mat=[[0,2,3,0],[0,6,7,0]]
    for _ in range(rot-1):mat=list(zip(*mat))[::-1]
    h,w=len(mat),len(mat[0])
    span=(w+1)*4*h
    put(post,'QQIIII',dst,span,w,h,4*(w+1),rot)
    put(c,'QQQQQQB',up,span,0x100000,0x200000,0,0x1800c,0)
    put(src,'8I',*range(1,9))
    put(rect,'4i',1,0,3,2)
    put(p,'I4xQ4IQI4xQQ',0,src,4,16,1,0,0,1,rect,0)
    u.mem_write(dst,bytes(span))
    assert call('Present',post,p,c)==0
    assert u.mem_read(dst,span)==b''.join(struct.pack('<'+'I'*(w+1),*row,0) for row in mat)
span=65*16
put(post,'QQIIII',dst,span,4,65,16,1)
put(rect,'4i',0,0,4,65)
put(c,'QQQQQQB',up,span,0x100000,0x100000,0,0x1800c,0)
assert call('Present',post,p,c)!=0
put(c+24,'Q',0x200000)
events.clear()
assert call('Present',post,p,c)==0 and len(events)==3
fail=True
assert call('Present',post,p,c)!=0 and len(events)==4
fail=False
assert call('Present',post,p,c)!=0 and len(events)==4
assert call("Present",post,p,0)!=0
assert call("Release",post,rect)!=0 and len(events)==4
print('PASS modeled POST acquire/release, rotations, dirty pixels, 3 batches, alias, failure and blocked retry')
