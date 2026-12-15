#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Execute native platform code from the signed board SYS. No host SMC."""
from struct import pack,unpack
import re
from unicorn import UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_PC as PC
from test_platform import Bus,Combined,P,M,A,X,SEQ,j,img,code,STOP,SP,LR,Z,META
from test_power import Power

N=P+0x3000
F=P+0x5000
STUB=P+0x7000
CORE=0x3d00000
GMU=CORE+0x68000
RSCC=CORE+0x50000
MMU=CORE+0xa0000
TBU=(CORE+0xe9000,CORE+0xed000)
RESET=[CORE+0x99058,CORE+0x99358,CORE+0x9958c]
BOOT=CORE+4*0x1f800
GX=CORE+4*0x1f8d0
AO=CORE+4*0x23b06
TABLE=P+0x9000
symbols={k:int(v,16) for k,v in re.findall(r'\s(\w+)\s+([0-9a-fA-F]{16})\s',
          (j/'build/board.map').read_text())}

class Native(Bus):
    def __init__(self,fail=None):
        super().__init__(fail)
        u=self.u
        self.stubs={}
        self.delays=0
        self.stalls=0
        self.smc=[]
        self.writes=[]
        self.syncs=[]
        self.valid=[]
        u.mem_map(MMU,0x60000)
        u.mem_write(P+8,pack('<Q',N))
        u.mem_write(P+32,pack('<2Q',symbols['native_op'],symbols['native_scm']))
        u.mem_write(N,pack('<6Q',CORE,GMU,RSCC,MMU,*TBU))
        u.mem_write(N+64,pack('<3I',72,76,77))
        u.mem_write(N+80,pack('<3Q',11,12,13))
        self.set(N+112,SEQ+17)
        u.mem_write(symbols['WdfFunctions_01015'],pack('<Q',F))
        def stub(at,name):
            pc=STUB+4*len(self.stubs)
            self.stubs[pc]=name
            u.mem_write(at,pack('<Q',pc))
            u.mem_write(pc,bytes.fromhex('c0035fd6'))
        for lib in img.DIRECTORY_ENTRY_IMPORT:
            for f in lib.imports:stub(f.address,f.name.decode())
        for i in (143,202):stub(F+i*8,i)
        u.hook_add(UC_HOOK_CODE,self.os,begin=STUB,end=STUB+0x1000)
        # Trap the real instruction at its PC, before CPU execution.
        text=next(s for s in img.sections if s.Name.startswith(b'.text'))
        offsets=[i for i in range(text.VirtualAddress,text.VirtualAddress+text.Misc_VirtualSize,4)
                 if code[i:i+4]==bytes.fromhex('030000d4')]
        assert len(offsets)==1
        pc=img.OPTIONAL_HEADER.ImageBase+offsets[0]
        u.hook_add(UC_HOOK_CODE,self.monitor,begin=pc,end=pc)
        from unicorn import UC_HOOK_MEM_WRITE,UC_HOOK_MEM_READ
        u.hook_add(UC_HOOK_MEM_READ,lambda *_:self.set(AO,0xff00003f),begin=AO,end=AO)
        u.hook_add(UC_HOOK_MEM_WRITE,self.write,begin=MMU,end=CORE+0xfffff)
        self.set(GX,3)
        self.set(BOOT,1)
        for i in range(10):self.set(RSCC+4*(0x346+i*0xa8),1)
        self.set(MMU,0x002b0406)
        self.set(MMU+32,0x4c017e18)
        self.set(MMU+36,0x40000015)
        for i,sid in enumerate([5,0x405,0,0x400,1,0x401]):
            self.set(MMU+0x800+4*i,0x80000000|sid)
            self.set(MMU+0xc00+4*i,int(i<2))
        for i in range(2):
            bank=MMU+0x20000+4096*i
            self.set(bank,1)
            self.set(bank+36,(2-i)<<16)
        for i in range(3):
            u.mem_write(N+256+16*i,pack('<QI',N,i))
            assert self.call('irq_enable',11+i,0)==0
        assert self.word(N+104)==7

    def set(self,at,v):self.u.mem_write(at,pack('<I',v))
    def word(self,at):return unpack('<I',self.u.mem_read(at,4))[0]

    def os(self,u,pc,sz,ctx):
        what=self.stubs[pc]
        a,b,c,d=[u.reg_read(X+i) for i in range(4)]
        ret=0
        if what==202:
            assert 11<=b<=13
            ret=N+256+16*(b-11)
        elif what==143:
            assert c==symbols['sync_irq'] and d==N
            self.syncs.append(b)
            if self.fail!=('irq',b):
                u.reg_write(X,b)
                u.reg_write(X+1,d)
                u.reg_write(PC,c)
                return
        elif what=='KeStallExecutionProcessor':
            self.stalls+=1
        elif what=='KeDelayExecutionThread':
            assert unpack('<q',u.mem_read(c,8))[0]==-300000
            self.delays+=1
        else:assert what=='KeGetCurrentIrql',what
        u.reg_write(X,ret)

    def monitor(self,u,pc,sz,ctx):
        fn,info,pas,pa,length,x5,cookie,x7=[u.reg_read(X+i) for i in range(8)]
        assert pas==13 and not x5 and not x7
        assert fn in (1,0x42000201,0x42000202,0x42000205,0x42000206)
        self.smc.append(fn)
        if fn==1:assert cookie==0xabcdef
        else:assert not cookie
        rc=result=0
        if self.fail=='busy' or (self.fail=='resume' and len(self.smc)==1):rc=-12
        if self.fail=='interrupt' or (self.fail=='resume' and len(self.smc)==2):rc=1
        if self.fail=='waitq':rc=2
        if self.fail==fn:result=1
        u.reg_write(X,rc&((1<<64)-1))
        u.reg_write(X+1,result)
        u.reg_write(X+6,0xabcdef)
        u.reg_write(PC,pc+4)

    def write(self,u,access,at,size,v,ctx):
        self.writes.append(at)
        if at==AO:self.set(AO,0xff00003f)
        if at in (CORE+4*0x16,CORE+4*0x3c45):self.set(at+4,v)
        for t in TBU:
            if at==t and self.fail!=('halt',t):self.set(t+0x20,2)
            if at==t+0x130 and v&0x40000:
                self.valid.append(t)
                if self.fail!=('capture',t):self.set(t+0x178,1)
                if self.fail==('pending',t):self.set(t+0x138,4)

    def call(self,name,*args):
        u=self.u
        u.reg_write(SP,P+0x1f000)
        u.reg_write(LR,STOP)
        for i,v in enumerate(args):u.reg_write(X+i,v)
        u.emu_start(symbols[name],STOP,count=2000000)
        assert u.reg_read(PC)==STOP
        return u.reg_read(X)&0xffffffff

    def run(self,name,*args):
        if name=='Recover':
            self.set(GX,0)
            self.set(BOOT,0)
        return super().run(name,*args)

def exercise():
    b=Native()
    t=bytearray(64)
    t[:9]=pack('<IIB',0x5047394b,64,1)
    t[36:]=pack('<7I',0x07030002,511,SEQ, Z,8192,2,2)
    for i in (36,40,44,48,52,56,60,None):
        data=t.copy()
        if i is not None:data[i:i+4]=bytes(4)
        data[9]=(-sum(data))&255
        b.u.mem_write(TABLE,bytes(data))
        b.u.mem_write(TABLE+64,pack('<6I',1,0,3,2,0,3))
        assert b.call('K60LeaseTable',TABLE,TABLE+64,TABLE+96)==(i is None)
    assert b.word(TABLE+96)==SEQ
    for bad in (11,12,13):
        b=Native(('irq',bad))
        assert not b.run('Claim',SEQ) and not b.smc
    for fail in ('busy','interrupt','waitq',0x42000201,0x42000202,0x42000205):
        b=Native(fail)
        assert not b.start() and not b.run('Drop')
        if fail=='busy':assert b.delays==20 and len(b.smc)==21
        if fail=='interrupt':assert len(b.smc)==64
    b=Native()
    assert b.run('Claim',SEQ)
    assert b.call('native_isr',11,0) and b.word(N+60)
    assert b.publish(META,4096) and not b.smc
    for fail in ['foreign','asid','tlb','rpmh','stale',0x42000206]+[
            (key,t) for t in TBU for key in ('pending','halt','capture')]:
        b=Native(fail)
        assert b.start()
        if fail=='foreign':b.set(MMU+0x800,0x80000007)
        if fail=='asid':b.set(MMU+0x20024,9<<16)
        if fail=='tlb':b.set(MMU+0x207f4,1)
        if fail=='rpmh':b.set(RSCC+4*0x346,0)
        if fail=='stale':b.set(TBU[1]+0x178,1)
        assert not b.run('Recover') and not b.run('Drop'),fail
    b=Native('resume')
    assert b.start() and b.run('Recover') and b.run('Drop')
    assert b.smc==[0x42000201,0x42000201,1,0x42000202,0x42000205,0x42000206]
    assert b.valid==list(TBU) and all(b.word(a)&1 for a in RESET)
    assert all(b.word(MMU+0xc00+4*i)==0x20000 for i in range(6))
    assert all(not b.word(MMU+0x20000+4096*i) for i in range(2))
    print('PASS firmware, KMDF, interrupted SMC, reset, dual TBU, SMMU and quarantine checks')
    for failure in [None,('pending',TBU[1])]:
        pair=Combined(failure)
        pair.bus=Native(failure)
        pair.verify()
        assert bool(pair.gpu.freed)==(not failure)
    print('PASS paired signed SYS callbacks. Simulated monitor, WDF, interconnect and GPU.')

if __name__=='__main__':exercise()
