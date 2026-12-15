#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Execute native platform code from the signed board SYS. No host SMC."""
from struct import pack,unpack
import re
from unicorn import UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_PC as PC
from test_platform import Bus,Combined,P,M,A,X,SEQ,j,img,code,STOP,SP,LR,Z,META
from test_driver import TABLE as OEM7
from test_power import Power,STATE,RSC,GCC,ZAP,TOKEN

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
        self.queries=[]
        self.writes=[]
        self.syncs=[]
        self.valid=[]
        self.steps=[]
        self.created_key=False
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
        for i in (143,202,131,141,304,305):stub(F+i*8,i)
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
        if hasattr(self,"mode"):return
        assert self.call("K60Reserve",N) and not self.call("K60Reserve",N+2048)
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
            assert c==symbols['sync_irq'] and d==unpack('<Q',u.mem_read(N+256+16*(b-11),8))[0]
            self.syncs.append(b)
            if self.fail!=('irq',b):
                u.reg_write(X,b)
                u.reg_write(X+1,d)
                u.reg_write(PC,c)
                return
        elif what=='ZwCreateKey':
            assert b==1 and d==0 and u.reg_read(X+5)==1
            name=unpack('<Q',u.mem_read(c+16,8))[0]
            assert self.word(c+24)&0x200
            size=unpack('<H',u.mem_read(name,2))[0]
            ptr=unpack('<Q',u.mem_read(name+8,8))[0]
            assert bytes(u.mem_read(ptr,size)).decode('utf-16le')==r'\Registry\Machine\SYSTEM\CurrentControlSet\Control\K60Pas13Consumed'
            if self.fail=='key-denied':ret=0xc0000022
            else:
                u.mem_write(a,pack('<Q',54321))
                self.set(u.reg_read(X+6),2 if self.fail=='replay' or self.created_key else 1)
                self.created_key=True
        elif what=='ZwClose':
            assert a==54321
            if self.fail=='close':ret=0xc0000001
        elif what=='KeStallExecutionProcessor':
            self.stalls+=1
        elif what=='KeDelayExecutionThread':
            assert unpack('<q',u.mem_read(c,8))[0]==-300000
            self.delays+=1
        else:assert what=='KeGetCurrentIrql',what
        u.reg_write(X,ret)

    def monitor(self,u,pc,sz,ctx):
        fn,info,pas,pa,length,x5,cookie,x7=[u.reg_read(X+i) for i in range(8)]
        if fn in (0x42000601,0x42000207) or (fn==1 and len(self.queries)==6 and
                not self.smc and self.fail=="query-resume"):
            assert self.created_key and info==1 and not (pa or length or x5 or x7)
            if fn==1:
                assert cookie==77 and pas==13
            else:
                self.queries.append((fn,pas))
                expected=[(0x42000601,0x02000200+i) for i in (1,2,5,6,7)]+[(0x42000207,13)]
                assert self.queries==expected[:len(self.queries)] and not cookie
            resume=fn==0x42000207 and self.fail=="query-resume"
            u.reg_write(X,1 if resume else 2 if self.fail=="query-waitq" else 0)
            u.reg_write(X+6,77)
            u.reg_write(X+1,int(self.fail!=("query",len(self.queries))))
            u.reg_write(PC,pc+4)
            return
        assert len(self.queries)==6
        assert pas==13 and not x5 and not x7
        assert fn in (1,0x42000201,0x42000202,0x42000205,0x42000206)
        assert self.created_key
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
        if at==CORE+0x38:assert not any(self.word(addr)&1 for addr in RESET)
        if at==CORE+4*0x16:self.set(at+4,v)
        if at==CORE+4*0x3c45:
            self.steps.append(v)
            assert self.steps==[1,2][:len(self.steps)]
            self.set(at+4,3 if self.fail==("gbif",v) else v)
        if at in RESET:assert self.steps==[1,2]
        for t in TBU:
            if at==t and self.fail!=('halt',t):self.set(t+0x20,2)
            if at==t+0x130 and v==0 and self.fail!="latched":self.set(t+0x178,0)
            if at==t+0x130 and v&0x40000:
                assert self.steps==[1,2]
                if len(self.valid)>=2:
                    assert all(not self.word(MMU+0x20000+4096*i) for i in range(2))
                    if self.fail==("late",t):self.set(t+0x138,1)
                    if self.fail=="dropped":self.set(TBU[0]+32,0)
                    if self.fail=="lost-arb":self.set(CORE+4*0x3c46,0)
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

B=P+0xa000
Q=P+0xb000
G=P+0xc000
class Plug(Native):
    def __init__(self,mode):
        self.mode=mode
        self.created=0
        self.maps=set()
        self.lease=bytearray(64)
        self.lease[:9]=pack('<IIB',0x5047394b,64,1)
        self.lease[36:]=pack('<7I',0x07030002,511,SEQ,Z,8192,2,2)
        self.lease[9]=(-sum(self.lease))&255
        import sys
        if len(sys.argv)==3:
            from pathlib import Path
            actual=Path(sys.argv[2]).read_bytes()
            assert actual[36:]==self.lease[36:] and not sum(actual)%256
            self.lease[:]=actual
        super().__init__()
        self.count=10 if mode=='old' else 12
        for i,(pa,size) in enumerate([(CORE,0x40000),(CORE+0x40000,65536),(RSCC,65536),
             (CORE+0x61000,2048),(GMU,0x37000),(MMU,0x40000),(0xb290000,65536),
             (TBU[0],4096),(TBU[1],4096)][:self.count-3]):
            if mode=='overlap' and pa==TBU[1]:pa=TBU[0]
            self.u.mem_write(Q+i*32,pack('<BBHQI',3,1,0,pa,size))
        for i,gsi in enumerate((332,336,337)):
            pos=Q+(self.count-3+i)*32
            self.u.mem_write(pos,pack('<BBHII',2,1,0,0,gsi))
            self.u.mem_write(pos+512,pack('<BBHII',2,1,0,0,72 if mode=='dup' else gsi-260))
        self.u.mem_write(G,pack('<HH',72,2))

    def os(self,u,pc,sz,ctx):
        name=self.stubs[pc]
        a,b,c,d,e=[u.reg_read(X+i) for i in range(5)]
        ret=0
        if name==202 and b==123:ret=B
        elif name==131:ret=0xc00000bb
        elif name==304:ret=self.count
        elif name==305:
            ret=Q+32*c+512*int(b==1 and c>=self.count-3)
        elif name==141:
            assert b==123 and self.created<3
            u.mem_write(e,pack('<Q',11+self.created))
            self.created+=1
        elif name=='ExEnumerateSystemFirmwareTables':
            data=b'OEM7'+(b'' if self.mode=='missing' else b'K9GP')
            u.mem_write(b,data);self.set(d,len(data))
        elif name=='ExGetSystemFirmwareTable':
            data=OEM7 if b==0x374d454f else bytes(self.lease)
            assert d==len(data)
            u.mem_write(c,data);self.set(e,len(data))
        elif name=='ExAllocatePool2':ret=P+0xe000
        elif name=='ExFreePoolWithTag':pass
        elif name=='MmMapIoSpaceEx':
            assert a not in self.maps
            self.maps.add(a);ret=a
        elif name=='MmUnmapIoSpace':self.maps.remove(a)
        elif name=='MmGetPhysicalAddress':ret=a
        else:return super().os(u,pc,sz,ctx)
        u.reg_write(X,ret)

    def check(self):
        rc=self.call('BoardPrepare',123,2,1)
        if self.mode in ('overlap','dup','missing'):
            assert rc and not self.maps and not self.created,(self.mode,rc)
            return
        assert not rc,(self.mode,rc)
        rc=self.call('FullQuery',123,0,G,0)
        if self.mode=='old':
            assert rc==0xc00000bb and not self.created
        else:
            assert not rc and self.created==3
            for i in range(3):assert not self.call('irq_enable',11+i,123)
            assert not self.call('BoardAcquireFull',B,G,192)
            assert self.word(G)==0x07030002
            for cmd,info,pa,n in [(1,130,META,0),(2,3,Z,4096),(5,1,0,0)]:
                if cmd!=2:
                    phys=Z if cmd==5 else META
                    self.u.mem_write(M,pack('<3Q',phys,phys,8192 if cmd==5 else 4096))
                    assert not self.call('pas_publish',B,M,2236 if cmd==5 else 4096)
                self.u.mem_write(A,pack('<3Q',13,pa,n))
                assert not self.call('pas_scm',B,0x42000200+cmd,info,A,A+32,A+40)
            self.set(GX,0)
            self.set(BOOT,0)
            assert not self.call('BoardRecover',B) and self.call('BoardStopped',B)==1
            self.call('BoardReleaseLease',B)
        assert not self.call('BoardRelease',123,1) and not self.maps

class Joined(Power):
    """Pass the real lower grant and results across two isolated ARM64 VMs."""
    def __init__(self,pending):
        super().__init__('reset' if pending else 'v7')
        self.gpu.set(MMU,0x002b0406)
        self.gpu.set(MMU+32,0x4c017e18)
        b=self.board=Plug('native')
        b.fail=('pending',TBU[1]) if pending else None
        assert not b.call('BoardPrepare',123,2,1)
        for i in range(3):assert not b.call('irq_enable',11+i,123)
        assert not b.call('FullQuery',123,0,G,0)
        b.call('BoardRef',B)

    def grant(self,p):
        b=self.board
        assert not b.call('BoardAcquireFull',B,G,192)
        grant=bytes(b.u.mem_read(G,192))
        assert unpack('<I',grant[4:8])[0]==SEQ
        self.u.mem_write(p,grant)
        # Relocate only VM-local virtual addresses and callback pointers.
        for off,addr in [(64,RSC),(88,GCC),(112,TOKEN),(152,ZAP)]:
            self.u.mem_write(p+off,pack('<Q',addr))
        for i,key in enumerate(('pas-ready','publish','scm')):self.hook(p+128+8*i,key)

    def fn(self,u,pc,size,ctx):
        b=self.board
        name=self.calls[pc]
        _,a,n,addr,rc,res=[u.reg_read(X+i) for i in range(6)]
        if name=='publish':
            cpu,phys,length=unpack('<3Q',u.mem_read(a,24))
            assert self.gpu.doorbells==[10]
            b.u.mem_write(M,pack('<3Q',phys,phys,length))
            ret=b.call('pas_publish',B,M,n)
            self.published+=1
        elif name=='scm':
            b.u.mem_write(A,bytes(u.mem_read(addr,24)))
            ret=b.call('pas_scm',B,a,n,A,A+32,A+40)
            u.mem_write(rc,bytes(b.u.mem_read(A+32,4)))
            u.mem_write(res,bytes(b.u.mem_read(A+40,8)))
            self.scm+=1
            self.gpu.set(STATE+20,self.scm)
        elif name=='recover':
            assert not self.gpu.freed
            self.events.append(name)
            b.u.mem_write(MMU,bytes(u.mem_read(MMU,0x40000)))
            b.set(GX,self.gpu.word(GX))
            b.set(BOOT,self.gpu.word(BOOT))
            ret=b.call('BoardRecover',B)
            self.drained=bool(b.call('BoardStopped',B))
            assert self.drained==(not b.fail)
        elif name=='stopped':ret=b.call('BoardStopped',B)
        elif name=='release':
            assert self.drained
            b.call('BoardReleaseLease',B)
            return super().fn(u,pc,size,ctx)
        elif name=='deref':
            b.call('BoardDeref',B)
            assert not b.call('BoardRelease',123,1) and not b.maps
            return super().fn(u,pc,size,ctx)
        elif name=='pas-ready':ret=b.call('pas_ready',B)
        elif name=='live':ret=b.call('BoardLive',B)
        else:return super().fn(u,pc,size,ctx)
        u.reg_write(X,ret)

def exercise():
    for mode in ('old','missing','overlap','dup','native'):Plug(mode).check()
    print('PASS signed lower filter PnP, legacy fallback, native lease, PAS and release')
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
    for fault in [("query",i) for i in range(1,7)]+["query-waitq"]:
        b=Native(fault)
        assert not b.run("Claim",SEQ) and not b.smc and not b.steps
        assert len(b.queries)==(fault[1] if isinstance(fault,tuple) else 1)
    b=Native("query-resume")
    assert b.start() and b.run("Recover") and b.run("Drop")
    print("PASS Windows PAS13 availability, interrupted probe and denials")
    for fault in ("key-denied","replay","close"):
        b=Plug("native")
        b.fail=fault
        assert b.call("BoardPrepare",123,2,1) and not b.created and not b.maps
        assert not b.smc and not b.writes
    b=Native()
    assert b.run("Claim",SEQ)
    b.set(symbols["transaction"],1)
    assert b.publish(META,4096) and b.secure(1,130,META)
    assert not b.run("Recover") and not b.run("Drop") and not b.smc
    b.set(symbols["transaction"],0)
    assert not b.publish(META,4096)
    for bad in (11,12,13):
        b=Native(('irq',bad))
        assert not b.run('Claim',SEQ) and not b.smc
    for fail in ('busy','interrupt','waitq',0x42000201,0x42000202,0x42000205):
        b=Native(fail)
        assert not b.start() and not b.run('Drop')
        if fail in ('waitq','interrupt'):
            prior=list(b.smc)
            assert not b.run('Recover') and b.smc==prior and not b.run('Drop')
        if fail=='busy':assert b.delays==20 and len(b.smc)==21
        if fail=='interrupt':assert len(b.smc)==64
    b=Native()
    assert b.run('Claim',SEQ)
    assert b.call('native_isr',11,0) and b.word(N+60)
    assert b.publish(META,4096) and not b.smc
    for fail in ['latched','dropped','lost-arb',('gbif',1),('gbif',2),'foreign','asid','tlb','rpmh','stale',0x42000206]+[
            (key,t) for t in TBU for key in ('pending','halt','capture','late')]:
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
    assert b.valid==list(TBU)*2 and all(b.word(a)&1 for a in RESET)
    assert all(b.word(MMU+0xc00+4*i)==0x20000 for i in range(6))
    assert all(not b.word(MMU+0x20000+4096*i) for i in range(2))
    print('PASS boot replay guard, GBIF client/AXI, second snapshot and late faults')
    print('PASS firmware, KMDF, interrupted SMC, reset, dual TBU, SMMU and quarantine checks')
    for failure in [None,('pending',TBU[1]),('late',TBU[0]),'lost-arb']:
        pair=Combined(failure)
        pair.bus=Native(failure)
        pair.verify()
        assert bool(pair.gpu.freed)==(not failure)
    for pending in (False,True):
        pair=Joined(pending)
        pair.verify()
        assert pair.board.smc==[0x42000201,0x42000202,0x42000205,0x42000206]
        assert pair.board.valid==list(TBU)*(1 if pending else 2)
        assert bool(pair.gpu.freed)==(not pending)
    print('PASS forwarded signed grant, PAS, first frame and drain vs retained DMA')
    print('PASS paired signed SYS callbacks. Simulated monitor, WDF, interconnect and GPU.')

if __name__=='__main__':exercise()
