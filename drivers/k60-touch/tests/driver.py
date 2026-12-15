#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the signed driver on ARM64 with a bit-level Goodix device and WDF model."""
from pathlib import Path
from struct import pack, unpack, pack_into
import re, sys
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X0, UC_ARM64_REG_LR as LR
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_SP as SP

if not __debug__:
    raise RuntimeError("enable assertions")
root=Path(sys.argv[1])
exe=pefile.PE(str(root/'package/K60Touch.sys'))
assert not exe.OPTIONAL_HEADER.DllCharacteristics&0x8000, 'terminal server aware SYS'
opt=exe.OPTIONAL_HEADER
sym={k:int(v,16) for k,v in re.findall(r'^\s+\w+:\w+\s+(\w+)\s+([0-9a-f]{16})\s',
                                       (root/'driver.map').read_text(),re.M)}
assert exe.FILE_HEADER.Machine==0xaa64 and opt.Subsystem==1
assert sym['FxDriverEntry']==opt.ImageBase+opt.AddressOfEntryPoint
assert exe.DIRECTORY_ENTRY_LOAD_CONFIG.struct.SecurityCookie==sym['__security_cookie']
assert all(s.Characteristics&0xa0000000!=0xa0000000 for s in exe.sections)
STOP,STUB,WDF,CTX,RES,OUT=[0x1000000+i*0x10000 for i in range(6)]
GPIO,AVDD,RSC=0xf110000,0xf147000,0x17a20000
RAIL=0x40120
CMD,EVENT=0x10180,0x10400

def checksum(s):
    return bytes(s)+pack('<H',sum(s)&65535)

def report(points):
    header=checksum(bytes([128,0,len(points),0,0,0]))
    return header+checksum(b''.join(pack('<BBHHH',i<<4,0,x,y,10) for i,x,y in points))

class Model:
    def __init__(self,case):
        self.case=case
        self.calls={}
        self.mapped=[]
        self.sent=[]
        self.time=1000
        self.reset=self.volts=self.up=False
        self.event=b''
        self.tx=None
        self.busy=0
        self.votes=[]
        self.u=u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        u.mem_map(opt.ImageBase,opt.SizeOfImage)
        u.mem_write(opt.ImageBase,bytes(exe.get_memory_mapped_image()))
        u.mem_map(STOP,0x100000)
        for d in exe.DIRECTORY_ENTRY_IMPORT:
            for imp in d.imports:
                self.hook(imp.address,imp.name.decode())
        u.mem_write(sym['WdfFunctions_01015'],pack('<Q',WDF))
        u.mem_write(sym['WdfDriverGlobals'],pack('<Q',42))
        for i in (55,62,66,75,77,116,126,152,157,202,265,270,304,305):
            self.hook(WDF+i*8,i)
        u.hook_add(UC_HOOK_CODE,self.stub,begin=STUB,end=STUB+4095)
        for i,(pa,size) in enumerate([(GPIO,0x6000),(AVDD,4096),(RSC,8192)]):
            u.mem_map(pa,size)
            u.mem_write(RES+i*32,pack('<BBHQI',3,2 if case=='shared' else 1,0,
                        pa+int(case=='mismatch' and i==2)*4096,size))
            u.hook_add(UC_HOOK_MEM_WRITE,self.write,begin=pa,end=pa+size-1)
        if case=='mux': self.set(GPIO,12)
        self.set(RSC,0x30000 if case=='v3' else 0x20700)
        self.set(RSC+12,(8<<12)|(16<<27))
        self.delta=0x20 if case=='v3' else 0x10
        self.set(RSC+0x14e0+self.delta+8,1)
        self.set(RSC+0x1780+self.delta+8,int(case!='busy'))
        if case=='irq': self.set(RSC+0xd00,8)
        if case in ('live','leased'): self.up=True

    def set(self,a,v):
        self.u.mem_write(a,pack('<I',v))

    def get(self,a):
        return unpack('<I',self.u.mem_read(a,4))[0]

    def hook(self,a,name):
        pc=STUB+4*len(self.calls)
        self.calls[pc]=name
        self.u.mem_write(a,pack('<Q',pc))
        self.set(pc,0xd65f03c0)

    def stub(self,u,pc,size,_):
        a,b,c,d,e,f=[u.reg_read(X0+i) for i in range(6)]
        k=self.calls[pc]
        v=0
        if isinstance(k,int): assert a==42
        if k==116: assert pack('<Q',sym['TouchAdd']) in u.mem_read(e,32)
        elif k==126:
            ids='ACPI\\VEN_K60T&DEV_9916\0ACPI\\K60T9916'+('1' if self.case=='id' else '')+'\0\0'
            data=ids.encode('utf-16le')
            u.mem_write(e,data);self.set(f,len(data))
        elif k==55:
            for name in ['TouchPrepare','TouchRelease','TouchEnter','TouchExit']:
                assert pack('<Q',sym[name]) in u.mem_read(c,128)
        elif k==62: assert c==1
        elif k==66: assert c==0x22
        elif k==75: u.mem_write(d,pack('<Q',123))
        elif k==77: assert b==123
        elif k==152: assert pack('<Q',sym['TouchRead']) in u.mem_read(c,96)
        elif k==157: v=123
        elif k==202: v=CTX
        elif k==265: self.result=c&0xffffffff,d
        elif k==270: u.mem_write(d,pack('<Q',OUT))
        elif k==304: v=2 if self.case in ('leased','unpowered','unbound') else 3
        elif k==305: v=RES+32*c
        elif k=='RtlCompareMemory': v=c if u.mem_read(a,c)==u.mem_read(b,c) else 0
        elif k=='MmMapIoSpaceEx':
            assert self.case not in ('absent','invalid','checksum','duplicate')
            assert c==0x204 and a in [GPIO,AVDD,RSC]
            if self.case!='map' or a!=RSC:
                self.mapped.append(a);v=a
        elif k=='MmUnmapIoSpace': self.mapped.remove(a)
        elif k=='ExEnumerateSystemFirmwareTables':
            assert a==0x41435049
            names=b'FACP' if self.case=='absent' else b'OEM8'*(2 if self.case=='duplicate' else 1)
            if self.case in ('leased','unpowered','ambiguous'): names+=b'K9GP'
            u.mem_write(b,names);self.set(d,len(names))
        elif k=='ExGetSystemFirmwareTable':
            assert self.case not in ('absent','duplicate')
            assert b==0x384d454f
            data=bytearray(pack('<4sIBB6s8sI4sII8s',b'OEM8',48,1,0,b'QCOMM ',b'K60TS001',
                                1,b'K60T',1,RAIL+int(self.case=='invalid'),b'ldoc2'))
            data[9]=-sum(data)&255
            if self.case=='checksum': data[9]^=1
            u.mem_write(c,bytes(data));self.set(e,len(data))
        elif k=='KeQueryInterruptTimePrecise': v=self.time*10000
        elif k in ('KeDelayExecutionThread','KeStallExecutionProcessor'): pass
        else: raise ValueError(k)
        u.reg_write(X0,v)

    def spi(self,addr):
        if not self.up: return bytes(1024)
        if addr==0x10014:
            return checksum(b'GOODIX'+bytes(4)+(b'9999' if self.case=='foreign' else b'9916')+bytes(12))
        if addr==0x10070:
            q=bytearray(198)
            pack_into('<H',q,0,200)
            q[32]=255 if self.case=='bad-list' else 2
            pack_into('<I',q,41,CMD)
            pack_into('<IHH',q,41+44,EVENT if self.case!='alias' else CMD,8,8)
            return checksum(q)
        if addr==CMD:
            return bytes([0,2 if self.case=='cmd' else 128])+bytes(14)
        if EVENT<=addr<EVENT+90: return self.event[addr-EVENT:].ljust(90,b'\0')
        raise ValueError(hex(addr))

    def write(self,u,kind,addr,size,v,_):
        assert size==4 and self.mapped
        if addr>=RSC:
            off=addr-RSC
            assert 0x14e0<=off<0x1780 or (off==0xd08 and v==8)
            self.votes.append((off,v))
            if off==0xd08: self.set(RSC+0xd04,0)
            if v==0x1010000:
                start=0x1514 if self.case=='v3' else 0x1510
                for i,value in enumerate([1800,1,7]):
                    at=RSC+start+i*(24 if self.case=='v3' else 20)
                    assert unpack('<III',u.mem_read(at,12))==(0x10108,RAIL+i*4,value)
                    self.set(at+12,0x10100)
                if self.case!='stale':
                    self.set(RSC+0xd04,8)
                    self.volts=True
            return
        assert addr in (AVDD,AVDD+4) or (GPIO<=addr<GPIO+0x6000 and (addr&4095) in (0,4))
        if addr==AVDD+4 and v==2:
            assert self.volts
            self.up=True
        if addr==GPIO+0x3004:
            if not v and self.get(GPIO+0x3000)&512:
                self.tx=bytearray(); self.bit=self.cur=0
            elif self.tx is not None:
                tx=self.tx;self.tx=None
                assert not self.bit and tx[0] in (240,241)
                a=int.from_bytes(tx[1:5],'big')
                if tx[0]==240:
                    if a==CMD:
                        assert tx[5:] in (bytes([0,0,5,144,0,149])+bytes(10),
                                           bytes([0,0,5,145,1,151])+bytes(10))
                        self.sent.append(tx[8])
                    else: assert a==EVENT and tx[5:]==b'\0'
                else: assert tx[5:8]==b'\xff'*3
        if addr!=GPIO+0x2004 or v!=2 or self.tx is None: return
        idx=len(self.tx)
        if idx==8 and self.bit==0:
            self.rx=self.spi(int.from_bytes(self.tx[1:5],'big')) if self.tx[0]==241 else bytes(1024)
        if idx>=8: self.set(GPIO+4,(self.rx[idx-8]>>(7-self.bit))&1)
        self.cur=self.cur*2+((self.get(GPIO+0x1004)>>1)&1)
        self.bit=(self.bit+1)%8
        if not self.bit: self.tx.append(self.cur);self.cur=0

    def call(self,key,*args):
        u=self.u;u.reg_write(SP,STUB-128);u.reg_write(LR,STOP)
        for i,x in enumerate(args): u.reg_write(X0+i,x)
        u.emu_start(sym[key],STOP,count=12000000)
        assert u.reg_read(PC)==STOP
        return u.reg_read(X0)&0xffffffff

    def poll(self,data):
        self.event=data
        self.call('TouchRead',10,11,64,0,0x226444)
        assert self.result==(0,64)
        return unpack('<6I20H',self.u.mem_read(OUT,64))

    def check(self):
        assert not self.call('DriverEntry',1,2)
        if self.call('TouchAdd',1,2):
            assert self.case=='id';return
        if self.call('TouchPrepare',123,2,1):
            assert self.case in ('map','mismatch','shared') and not self.mapped;return
        assert not self.call('TouchEnter',123,0)
        if self.case in ('leased','unpowered'): assert RSC not in self.mapped and not self.votes
        f=self.poll(b'')
        assert f[0]==0x99160001
        if self.case in ('absent','invalid','checksum','duplicate','ambiguous','unbound'):
            assert not self.mapped and not self.votes and not self.sent
            assert f[1]==2 and f[3]==0 and f[5]==0
        elif self.case in ('ok','v3','live','leased'):
            assert f[1]==8 and self.sent==[144,145] and bool(self.votes)==(self.case not in ('live','leased'))
            for n in range(1,11):
                pts=[(i,i*1599,i*3555) for i in range(n)]
                f=self.poll(report(pts))
                assert f[3]==(1<<n)-1 and f[6:6+2*n]==tuple(k for _,x,y in pts for k in (x,y))
            f=self.poll(report([]));assert f[3]==0
            f=self.poll(report([(9,14400,32000)]));assert f[3]==512
            for bad in (report([(0,1,1),(0,2,2)]),report([(10,1,1)]),report([(0,14401,0)])):
                f=self.poll(bad)
            assert f[3]==0 and f[4]==3
            f=self.poll(report([(3,20,30)])); assert f[3]==8
            self.time+=1000; assert not self.poll(b'')[3]
            assert self.poll(checksum(bytes([64,0,3,0,0,0])))[1]==8 and len(self.sent)==4
            for args in ((63,0,0x226444),(64,1,0x226444),(64,0,0x226448)):
                self.call('TouchRead',10,11,*args);assert self.result==(0xc0000010,0)
        else:
            assert f[1] in (2,3,4,5,6),f
            if self.case in ('mux','irq','invalid','checksum','duplicate','busy'): assert not self.votes
            if self.case!='cmd': assert not self.sent
        assert not self.call('TouchExit',123,3)
        assert not self.call('TouchRelease',123,1) and not self.mapped
        for i in range(6): assert self.get(GPIO+i*4096)==(12 if not i and self.case=='mux' else 0)

cases='id mismatch shared map mux absent invalid checksum duplicate busy irq stale foreign bad-list alias cmd live ok v3 leased unpowered unbound ambiguous'
for case in cases.split():
    Model(case).check()
    print('PASS',case,flush=True)
print('ARM64 signed SYS:',len(cases.split()),'simulated cases. No phone or physical SPI traffic.')
