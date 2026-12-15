#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the linked K60Board.sys ARM64 functions with a fake parent bus."""
from struct import pack,unpack
import re
import pefile
from unicorn import UC_HOOK_MEM_WRITE,Uc,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X,UC_ARM64_REG_LR as LR,UC_ARM64_REG_SP as SP
from test_power import Power,j,SEQ

P=0x100000
M=P+512
A=M+32
OP=P+4096
SCM=OP+4
STOP=OP+8
Z=0x8b91a000
META=0x820001000
img=pefile.PE(str(j/'package/K60Board.sys'))
assert img.FILE_HEADER.Machine==0xaa64 and img.OPTIONAL_HEADER.DATA_DIRECTORY[4].Size
code=img.get_memory_mapped_image()
symbols={k:int(v,16) for k,v in re.findall(r'\s(K60\w+)\s+([0-9a-fA-F]{16})\s',
          (j/'build/board.map').read_text())}

class Bus:
    def __init__(self,fail=None):
        self.fail=fail
        self.ops=[]
        self.calls=[]
        self.reg={}
        self.irqs=set()
        u=self.u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        base=img.OPTIONAL_HEADER.ImageBase
        u.mem_map(base,(len(code)+4095)&~4095)
        u.mem_write(base,code)
        u.mem_map(P,0x20000)
        u.mem_map(0x3d00000,0xa0000)
        u.mem_write(P+88,pack('<QQ3I',0x3d00000,0x3d68000,72,76,77))
        u.hook_add(UC_HOOK_MEM_WRITE,self.write,begin=0x3d00000,end=0x3d9ffff)
        u.mem_write(P+32,pack('<QQ',OP,SCM))
        u.mem_write(OP,bytes.fromhex('c0035fd6')*2)
        u.hook_add(UC_HOOK_CODE,self.fn,begin=OP,end=SCM)

    def write(self,u,access,addr,size,v,ctx):
        k=(addr-0x3d00000)//4
        assert self.ops[-1]==8 and k in (0x1f800,0x16,0x3c45,0x43)
        self.reg[k]=v
        if k in (0x16,0x3c45) and self.fail!=('timeout',k):self.reg[k+1]=v

    def fn(self,u,pc,size,ctx):
        _,gen,op,k,v,out,res=[u.reg_read(X+i) for i in range(7)]
        assert gen==(SEQ if pc==OP and op==1 else SEQ+17)
        if pc==SCM:
            self.calls.append(op)
            assert unpack('<3Q',u.mem_read(v,24))[0]==13
            if op==0x42000206:
                assert k==1 and unpack('<3Q',u.mem_read(v,24))==(13,0,0)
            u.mem_write(out,pack('<i',-1 if self.fail=='transport' and op==0x42000201 else 0))
            u.mem_write(res,pack('<q',-1 if self.fail==op else 0))
            u.reg_write(X,0)
            return
        self.ops.append(op)
        if self.fail==op or self.fail==(op,k):
            u.reg_write(X,1)
            return
        ans=0
        if op==1:
            assert (k,v)==(13,Z)
            ans=0 if self.fail=='zero' else SEQ if self.fail=='repeat' else SEQ+17
        elif op==2:
            assert k in (332,336,337) and k not in self.irqs
            assert v==k-260
            self.irqs.add(k)
        elif op==3:
            assert k in self.irqs
            if self.fail=='irq-loss' and 6 in self.ops:
                u.reg_write(X,1)
                return
        elif op==6:ans=2 if self.fail=='cold' else 1
        elif op==7:
            ans=self.reg.get(k,0)
            if self.fail=='stale' and k==0x17:ans=1
            if self.fail=='gx-off' and k==0x1f8d0:ans=3
            if self.fail=='ifpc' and k==0x1f8ec:ans=1
            u.mem_write(0x3d00000+k*4,pack('<I',ans))
        elif op==8:
            assert k in (0x1f800,0x16,0x3c45,0x43)
        elif op==11:ans=gen-int(self.fail=='old')
        elif op==12:assert k==0x3f
        elif op==13:assert k==3
        elif op==15:self.irqs.remove(k)
        elif op==16:assert not self.irqs
        u.mem_write(out,pack('<I',ans))
        u.reg_write(X,0)

    def run(self,name,*args):
        u=self.u
        u.reg_write(SP,P+0x1f000)
        u.reg_write(LR,STOP)
        for i,v in enumerate((P,*args)):u.reg_write(X+i,v)
        u.emu_start(symbols['K60'+name],STOP,count=2000000)
        assert u.reg_read(UC_ARM64_REG_PC)==STOP
        return u.reg_read(X)&0xffffffff

    def publish(self,pa,n):
        self.u.mem_write(M,pack('<3Q',0x600000,pa,8192 if pa==Z else 4096))
        return self.run('Publish',M,n)

    def secure(self,cmd,info,pa=0,n=0,pas=13):
        self.u.mem_write(A,pack('<3Q',pas,pa,n))
        return self.run('Secure',0x42000200+cmd,info,A,A+32,A+40)

    def start(self):
        assert self.run('Claim',SEQ) and not self.run('Claim',SEQ)
        assert self.secure(5,1) and self.publish(Z,4096)
        if self.publish(META,4096):
            assert self.fail==5
            return False
        assert self.secure(1,130,META,pas=14) and self.secure(1,130,META+4096)
        assert not self.calls
        return (not self.secure(1,130,META) and not self.secure(2,3,Z,4096)
                and not self.publish(Z,2236) and not self.secure(5,1))

from unicorn.arm64_const import UC_ARM64_REG_PC

# Forward the main signed KMD's actual callbacks through the board binary.
# The underlying transport, IRQ controller and MMIO responses remain modeled.
class Combined(Power):
    def __init__(self,fail):
        self.bus=Bus(fail)
        super().__init__('reset' if fail else 'v7')
        self.gpu.set(0x3da0000,0x002b0406)
        self.gpu.set(0x3da0020,0x4c017e18)

    def fn(self,u,pc,size,ctx):
        name=self.calls[pc]
        b=self.bus
        _,a,n,addr=[u.reg_read(X+i) for i in range(4)]
        if name=='acquire':assert b.run('Claim',SEQ)
        if name=='publish':assert not b.publish(unpack('<3Q',u.mem_read(a,24))[1],n)
        if name=='scm':
            pas,pa,length=unpack('<3Q',u.mem_read(addr,24))
            assert not b.secure(a-0x42000200,n,pa,length,pas)
        if name=='recover':
            assert not self.gpu.freed and bool(b.run('Recover'))==(not b.fail)
        if name=='release':assert b.run('Drop')
        super().fn(u,pc,size,ctx)

if __name__=='__main__':
    for fault in ['zero','repeat',(2,332),(2,336),(2,337),3,1]:
        b=Bus(fault)
        assert not b.run('Claim',SEQ) and not b.irqs
    for fault in [5,'transport',0x42000201,0x42000202,0x42000205]:
        b=Bus(fault)
        assert not b.start() and b.secure(5,1)
        assert b.run('Recover') and b.run('Drop')
    failures=['irq-loss',6,7,8,10,11,12,13,14,0x42000206,'old','ifpc','stale',('timeout',0x16),('timeout',0x3c45)]
    for fault in failures:
        b=Bus(fault)
        assert b.start() and not b.run('Recover') and not b.run('Drop'),fault
        assert not b.run('Recover') and len(b.irqs)==3
    for mode in (None,'gx-off','cold'):
        b=Bus(mode)
        assert b.start() and b.run('Recover') and b.run('Drop')
        assert not b.irqs and b.calls==[0x42000201,0x42000202,0x42000205,0x42000206]
        assert [i for i in b.ops if i>=10]==[10,11,12,13,14,15,15,15,16]
        assert (0x43 in b.reg)==(mode is None)
        if mode=='cold':assert not b.reg
    for vector in (0,72):
        b=Bus()
        b.u.mem_write(P+108,pack('<I',vector))
        assert not b.run('Claim',SEQ) and not b.ops
    print('PASS 32 board scenarios including 15 quarantine paths')
    for fault in (None,'old',10,13):
        pair=Combined(fault)
        pair.verify()
        assert bool(pair.gpu.freed)==(not fault)
    print('PASS 4 signed KMD + board paths, modeled parent and GPU')
