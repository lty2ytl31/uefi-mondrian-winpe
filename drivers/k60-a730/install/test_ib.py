#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Forward the ARM64 ICD DeviceIoControl into the signed SYS in a second VM."""
import sys
from struct import pack,unpack,unpack_from
from pathlib import Path
from ctypes import CDLL,c_float
from test_power import Power, HIGH, MMU, CORE, X0, j
from test_driver import OUTPUT
from arm64 import Arm64,base
from unicorn.arm64_const import UC_ARM64_REG_S0 as S0

INPUT,PIXELS,OP=3128,65552,0x22e0c8
IB,RECTS,OUT=base+0x1000,base+0x2000,base+0x4000
TTBR=MMU+0x20020
def pixel(x,y,draws):
    return next(c for l,t,w,h,c in reversed(draws) if l<=x<l+w and t<=y<t+h)

class Board(Power):
    active=False
    fault=''
    def __init__(self):
        super().__init__('ok')
        m=self.gpu
        for key,args in [('DriverEntry',(1,2)),('K60Add',(1,2)),('K60Prepare',(123,2,1)),
                         ('K60D0Entry',(123,0))]:
            assert not self.call(key,*args)
        assert m.doorbells==[10,12,23,563] and not m.hold
        self.boot=m.wide(TTBR)
        self.jobs=[]
        self.active=True
        m.ib=self

    def end(self):
        self.active=False
        self.gpu.hold=False  # simulated board reset terminates even a wedged hold
        assert not self.call('K60D0Exit',123,3)
        assert not self.call('K60Release',123,1)
        assert self.drained and sorted(self.gpu.freed)==self.gpu.alloc and not self.alloc

    def fn(self,u,pc,sz,ctx):
        name=self.calls[pc]
        m=self.gpu
        if self.active and name in (269,270):
            assert u.reg_read(X0+2)==(INPUT if name==269 else PIXELS)
            u.mem_write(u.reg_read(X0+3),pack('<Q',OUTPUT))
            u.reg_write(X0,0)
            return
        if self.active and name=='MmFreeContiguousMemorySpecifyCache':
            assert m.wide(TTBR)==self.boot and not m.hold
            assert u.reg_read(X0)>=m.alloc[12][0]
            return m.external(u,pc,sz,ctx)
        if self.active and name=='MmGetPhysicalAddress' and self.fault=='alias':
            u.reg_write(X0,m.alloc[0][0]+HIGH)
            return
        if self.active and name=='MmAllocateContiguousMemorySpecifyCache' and self.fault=='oom':
            u.reg_write(X0,0)
            return
        if name=='recover' and m.freed:
            assert all(a>=m.alloc[12][0] for a,b in m.freed)
            old=m.freed
            m.freed=[]
            super().fn(u,pc,sz,ctx)
            m.freed=old
            return
        return super().fn(u,pc,sz,ctx)

    def walk(self,va,cmd=False):
        m=self.gpu
        e=m.wide(TTBR)
        lo=m.alloc[-1][0]
        assert e>>48==2 and e!=self.boot
        for shift in (30,21,12):
            table=(e&0xfffffffff000)-HIGH
            assert lo<=table<lo+65536
            e=m.wide(table+8*((va>>shift)&511))
            if not e:return None
            assert e&3==3
        assert e&(1<<10) and bool(e&128)==cmd and bool(e&(3<<53))!=cmd
        return (e&0xfffffffff000)-HIGH+(va&4095)

    def execute(self,pos):
        m=self.gpu
        assert m.hold and pos==m.doorbells[-1]+12
        m.doorbells.append(pos)
        ring=m.alloc[5][0]
        w=unpack('<12I',self.u.mem_read(ring+4*(pos-12),48))
        assert w[0]==0x70bf8003 and w[2]==0 and w[4:9]==(0x70460001,33,0x70268000,0x70460004,0x8000031)
        assert w[10]==0 and w[11]!=0
        cmd=self.walk(w[1],True)
        assert cmd==m.alloc[-4][0] and self.walk(w[1]+4096) is None
        assert self.walk(w[9])==m.alloc[-2][0]
        assert all(self.walk(p) is None for p in self.jobs)
        self.jobs.append(w[1])
        data=unpack('<%dI'%w[3],self.u.mem_read(cmd,w[3]*4))
        assert data[:10]==(0x488c0101,0,0x408c0001,0xf03080,0x48840001,0xf03080,
                            0x48b2d201,0x20000000,0x40a9bf01,0xf180)
        for i in range(10,w[3],16):
            p=data[i:i+16]
            assert (p[0],p[5],p[8],p[9],p[11],*p[13:])==(0x488c2c04,0x48840502,0x408c1704,48,0,0x702c0001,3,0x70268000)
            l,t,r,b=p[6]&65535,p[6]>>16,p[7]&65535,p[7]>>16
            target=self.walk(p[10])
            assert target==m.alloc[-3][0] and p[10]!=0x302100
            for y in range(t,b+1):
                start=self.walk(p[10]+(p[12]<<6)*y+l*4)
                self.u.mem_write(start,bytes(p[1:5])*(r-l+1))
        if self.fault=='pixel':m.set(target,0)
        if self.fault=='guard':m.set(target+m.alloc[-3][1]-4,0)
        if self.fault=='smmu':m.set(MMU+0x20058,2)
        if self.fault=='timeout':
            m.time+=500001
            return
        m.set(self.walk(w[9]),w[11]+int(self.fault=='stale'))
        m.set(CORE+4*0x806,pos)

    def request(self,raw):
        self.u.mem_write(OUTPUT,raw)
        self.call('K60Request',10,11,PIXELS,len(raw),OP)
        code,n=self.reply
        if code:assert n==0
        return bytes(self.u.mem_read(OUTPUT,n)) if n else None

class Client(Arm64):
    def external(self,u,addr,size,ctx):
        name=self.calls[addr]
        if name=='nextafterf':
            fn=CDLL('libm.so.6').nextafterf
            fn.argtypes=(c_float,c_float)
            fn.restype=c_float
            x,y=[unpack('<f',pack('<I',u.reg_read(S0+i)))[0] for i in range(2)]
            u.reg_write(S0,unpack('<I',pack('<f',fn(x,y)))[0])
        elif name=='DeviceIoControl':
            h,op,src,n,dst,cap,num,ov=[u.reg_read(X0+i) for i in range(8)]
            assert (h,op,n,cap,ov)==(731,OP,INPUT,PIXELS,0)
            result=self.board.request(bytes(u.mem_read(src,n)))
            if result:u.mem_write(dst,result)
            u.mem_write(num,pack('<I',len(result or b'')))
            u.reg_write(X0,int(bool(result)))
        else:super().external(u,addr,size,ctx)
    def encode(self,w,h,draws):
        self.u.mem_write(RECTS,b''.join(pack('<5I',*r) for r in draws))
        return self.call('K60EncodeR2D',IB,w,h,RECTS,len(draws))
    def send(self):
        return self.call('K60SubmitPM4',731,IB,OUT)
    def check(self,w,h,draws):
        assert self.encode(w,h,draws) and self.send()
        a,x,y,f=unpack('<4I',self.u.mem_read(OUT,16))
        assert (a,x,y)==(0x73040001,w,h) and f
        expected=b''.join(pack('<I',pixel(x,y,draws)) for y in range(h) for x in range(w))
        assert self.u.mem_read(OUT+16,len(expected))==expected
        assert self.board.gpu.wide(TTBR)==self.board.boot

if __name__=='__main__':
    c=Client(j.parent/'artifacts/vulkan_freedreno.dll')
    draws=[(0,0,37,23,0xffe04010),(3,9,17,10,0x8000ff00),(11,12,22,8,0xff28a0f0)]
    assert not c.encode(1,1,draws) and not c.encode(37,23,draws[1:])
    c.board=b=Board()
    c.check(1,1,[(0,0,1,1,0x12345678)])
    c.check(128,128,[(0,0,128,128,0xaabbccdd)])
    c.check(37,23,draws)
    c.check(37,23,draws[:1]+[draws[1]]*47)
    assert c.encode(37,23,draws)
    raw=bytes(c.u.mem_read(IB,INPUT))
    for index,value in [(0,0),(1,129),(2,0),(3,999),(3,11),(4,0),(14,0x70bf8003),
                        (15,256),(20,3),(21,999),(24,0x302100),(25,1),(26,88),
                        (27,0x703d0003),(28,5),(29,0),(781,1)]:
        bad=raw[:4*index]+pack('<I',value)+raw[4*index+4:]
        assert not b.request(bad) and b.reply[0]==0xc000000d,(index,b.reply)
    assert len(b.jobs)==4 and len(b.gpu.freed)==16
    for fault in ('oom','alias'):
        b.fault=fault
        assert not c.send() and len(b.jobs)==4
    b.fault=''
    c.check(37,23,draws)
    b.end()
    print('5 submissions, 17 malformed streams, OOM and physical alias rejected. Readback exact.')
    for fault in ('pixel','guard','smmu','timeout','stale','tlb'):
        c.board=b=Board()
        b.fault=fault
        if fault=='tlb':b.gpu.set(MMU+0x207f4,1)
        assert not c.send(),fault
        assert not c.send() and len(b.jobs)<=1
        if fault in ('smmu','timeout','stale','tlb'):assert not b.gpu.freed
        b.end()
        print(fault,'failed closed and drained')
