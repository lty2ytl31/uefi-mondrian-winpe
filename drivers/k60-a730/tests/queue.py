# SPDX-License-Identifier: GPL-2.0-only
"""Execute the WDK POST -> temporary GPU context -> ring path."""
from first import Model, STATE, base, CRS, ZAP, SEQ, X0, POOL, HIGH, MMU, CORE, packet
from struct import pack, unpack, iter_unpack

FB, UP, SRC = 0xb8000000,0x50000000,0x60000000
SIZE = 5760*3200
TTBR = MMU+0x20020

class Queue(Model):
    active=False
    def external(self,u,addr,size,ctx):
        if self.active and self.calls[addr]=='ExAllocatePool2':
            assert not self.pool and u.reg_read(X0)==64 and u.reg_read(X0+1)<4096
            self.pool=True
            u.mem_write(POOL,bytes(4096))
            u.reg_write(X0,POOL)
            return
        super().external(u,addr,size,ctx)

    def walk(self,va,role):
        e=self.wide(TTBR)
        assert e!=self.boot and e>>48==2
        for shift in (30,21,12):
            table=(e&0xfffffffff000)-HIGH
            assert self.alloc[-1][0]<=table<self.alloc[-1][0]+65536
            e=self.wide(table+8*((va>>shift)&511))
            if not e:return None
            assert e&3==3
        assert bool(e&128)==(role in ('cmd','upload'))
        assert bool(e&(3<<53))==(role!='cmd')
        return (e&0xfffffffff000)+(va&4095)-(0 if role=='post' else HIGH)

    def execute(self,pos):
        assert self.hold
        if self.doorbells[-1]==8183:
            assert pos==12
            assert unpack('<9I',self.u.mem_read(self.alloc[5][0]+4*8183,36))==(packet(0x10,8),)+(0,)*8
        else:
            assert pos==self.doorbells[-1]+12
        self.doorbells.append(pos)
        ring=self.alloc[5][0]
        w=unpack('<12I',self.u.mem_read(ring+4*(pos-12),48))
        assert w[0]==packet(0x3f,3) and w[3]<=192 and not w[3]%6
        cmd=self.walk(w[1],'cmd')
        assert cmd==self.alloc[-4][0]
        assert self.walk(w[1]+4096,'cmd') is None
        for op,n,r,rh,d,dh in iter_unpack('<6I',self.u.mem_read(cmd,4*w[3])):
            assert op==packet(0x75,5) and not rh and not dh
            src=self.walk(r,'upload')
            dst=self.walk(d,'post')
            assert self.alloc[-3][0]<=src<=self.alloc[-3][0]+self.alloc[-3][1]-4*n
            assert FB<=dst<=FB+SIZE-4*n
            assert self.walk(r+4*n-1,"upload")==src+4*n-1
            assert self.walk(d+4*n-1,"post")==dst+4*n-1
            self.u.mem_write(dst,bytes(self.u.mem_read(src,4*n)))
        fence=self.walk(w[9],'fence')
        assert fence==self.alloc[-2][0]
        self.set(fence,0 if self.stale=="timeout" else w[11]+int(self.stale))
        self.set(CORE+4*0x806,pos)

    def exercise(self,stale):
        self.stale=stale
        assert self.call("registration")==0
        for addr in (FB,UP,SRC):self.u.mem_map(addr,SIZE)
        assert not self.call('start',STATE,0,base,CRS,ZAP,SEQ)
        self.ib=self
        self.active=True
        self.boot=self.wide(TTBR)
        if not stale:
            self.call('near_end',STATE)
            self.active=False
            self.doorbells[-1]=8183
            self.set(CORE+4*0x806,8183)
            self.u.mem_write(CORE+4*0x807,bytes(pack('<I',8183)))
            self.active=True
        before=len(self.doorbells)
        def draw(bad):return self.call('screen',STATE,FB,UP,SRC,bad)&0xffffffff
        for bad in (1,2,3,4):
            assert draw(bad) and len(self.doorbells)==before and not self.pool
        for y in [*range(33),3199]:
            self.u.mem_write(SRC+y*5760,bytes([y%255+1])*5760)
        status=draw(0)
        if stale:
            assert status and draw(0) and len(self.doorbells)==before+1 and self.pool
        else:
            assert not status,(hex(status),self.report())
            assert self.wide(TTBR)==self.boot and not self.pool and len(self.doorbells)==before+3
            for y in [*range(33),3199]:
                x,n=(3,5) if y==3199 else (0,1440)
                expect=(bytes(4*x)+bytes([y%255+1])*(4*n)).ljust(5760,b'\0')
                assert self.u.mem_read(FB+y*5760,5760)==expect
        self.active=False
        self.hold=False
        assert not self.call('release',STATE,1)
        assert not self.pool and sorted(self.freed)==self.alloc

if __name__=='__main__':
    for fault in (False,True):
        Queue('ok').exercise(fault)
    print('PASS modeled ARM64 POST queue: SMMU, dirty rows, disjoint batches, stale fence and reset')
