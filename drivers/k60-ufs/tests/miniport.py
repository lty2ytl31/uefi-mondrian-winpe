#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the signed ARM64 image with a small Storport and DMA fault model.

Only reads from the model's regular file. Writes terminate in Python memory.
Structure offsets are from WDK 10.0.28000.0 for ARM64 (storport.h).
"""
from pathlib import Path
import sys
import struct as st
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
import unicorn.arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import layout as m

STUB, STOP, DATA = 0x1000000, 0x1010000, 0x2000000
STACK, CFG, RNG, EXT = DATA+0x10000, DATA+0x11000, DATA+0x11400, DATA+0x20000
DMA, REQ, SENSE, BUF = DATA+0x30000, DATA+0x60000, DATA+0x61000, DATA+0x64000
BAR = 0x1d84000
PAGE = 4096
USE = m.DISK*m.BS
READ, WRITE = 0x40, 0x80
P = st.pack


def check(ok, label):
    m.check(ok, label)


class Mini:
    def __init__(self, pe, backing, error=None, pci=False):
        self.u = u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.backing = backing
        self.error = error
        self.pci = pci
        self.reg = {0: 0x0107001f, 8: 0x410 if pci else 0x300, 0x30: 0x10f, 0x34: 1}
        self.req = []
        self.mmio = []
        self.done = []
        self.log = []
        self.cache = {}
        self.bus = 0x100100000 if pci else 0xb0000000
        self.hang = False
        self.stalls = 0
        self.mmio_bar = 0x3efe0000 if pci else BAR
        self.mmio_span = 0x1000 if pci else 0x15000
        base = pe.OPTIONAL_HEADER.ImageBase
        u.mem_map(base, (pe.OPTIONAL_HEADER.SizeOfImage+4095) & -4096)
        u.mem_write(base, pe.get_memory_mapped_image())
        u.mem_map(STUB, 0x20000)
        u.mem_map(DATA, 0xa0000)
        # Simulate the loader-provided security cookie, then enter GsDriverEntry.
        cookie = pe.DIRECTORY_ENTRY_LOAD_CONFIG.struct.SecurityCookie
        self.put(cookie,'Q',0x56789abcdef0)
        self.imports = {}
        for i in pe.DIRECTORY_ENTRY_IMPORT:
            check(i.dll.lower() == b'storport.sys', i.dll)
            for imp in i.imports:
                fn = STUB+len(self.imports)*4
                self.imports[fn] = imp.name.decode()
                self.put(imp.address,'Q',fn)
                self.put(fn,'I',0xd65f03c0)
        u.hook_add(UC_HOOK_CODE,self.stub,begin=STUB,end=STUB+4095)
        self.put(CFG,'I',224)
        self.put(CFG+8,'I',5 if pci else 0)
        self.put(CFG+52,'IQ',1,RNG)
        self.put(RNG,'QIB',self.mmio_bar,self.mmio_span,1)
        check(self.call(base+pe.OPTIONAL_HEADER.AddressOfEntryPoint,DATA+8,DATA+16) == 0,
              'StorPortInitialize')

    def put(self, addr, fmt, *args):
        self.u.mem_write(addr,P('<'+fmt,*args))

    def get(self, addr, fmt='I'):
        return st.unpack('<'+fmt,self.u.mem_read(addr,st.calcsize('<'+fmt)))[0]

    def call(self, addr, *args):
        self.u.reg_write(arm.UC_ARM64_REG_SP,STACK)
        self.u.reg_write(arm.UC_ARM64_REG_LR,STOP)
        for i, v in enumerate(args):
            self.u.reg_write(arm.UC_ARM64_REG_X0+i,v)
        self.u.emu_start(addr, STOP, count=15000000)
        check(self.u.reg_read(arm.UC_ARM64_REG_PC)==STOP, 'ARM64 instruction budget')
        return self.u.reg_read(arm.UC_ARM64_REG_X0)&0xffffffff

    def stub(self, u, pc, size, user):
        name = self.imports[pc]
        a,b,c,d,e,f = [u.reg_read(arm.UC_ARM64_REG_X0+i) for i in range(6)]
        result = 0
        if name == 'StorPortInitialize':
            check(self.get(c)==208 and self.get(c+76)==1 and self.get(c+88,'B')==3 and
                  self.get(c+90,'B') and self.get(c+92,'B'),
                  'initialization parameters')
            self.init,self.start,self.isr,self.find,self.reset,self.ctrl = [
                self.get(c+i,'Q') for i in (8,16,24,32,40,120)]
        elif name == 'StorPortGetBusData':
            self.put(e,'I',0x131b36 if self.error!='pci-id' else 0x141b36)
            result = 4
        elif name == 'StorPortGetDeviceBase':
            check((d,e,f)==(self.mmio_bar,self.mmio_span,0), 'access range')
            result = BAR
        elif name == 'StorPortGetUncachedExtension':
            check(c == 0x21000, 'DMA buffer size')
            result = 0 if self.error=='allocate' else DMA
        elif name == 'StorPortGetPhysicalAddress':
            self.put(d,'I',PAGE)
            result = self.bus+c-DMA
            if self.error=='discontinuous' and c>DMA:
                result += PAGE
        elif name == 'StorPortReadRegisterUlong':
            result = self.reg.get(b-BAR,0)
        elif name == 'StorPortWriteRegisterUlong':
            offset = b-BAR
            check(offset in (0x20,0x24,0x50,0x54,0x58,0x5c,0x60), ('MMIO',offset))
            self.mmio.append((offset,c))
            if offset==0x20:
                self.reg[offset] = self.reg.get(offset,0)&~c
            else:
                self.reg[offset] = c
            if offset==0x24 and c and self.error in ('mask','mask-stuck'):
                self.reg[0x24]=0
                if self.error=='mask-stuck': self.reg[0x58]=1
            if offset==0x58:
                check(c==1, 'one transfer slot')
                self.doorbell()
            if offset==0x5c:
                check(c==0xfffffffe and self.hang,'abort only slot zero')
                if self.error=='abort-ok':
                    self.reg[0x58]=0
        elif name == 'StorPortMoveMemory':
            u.mem_write(a, bytes(u.mem_read(b,c)))
        elif name == 'StorPortNotification':
            check(a==0 and b==EXT, ('completion',a,b))
            self.done.append(c)
        elif name == 'StorPortCompleteRequest':
            self.done.append('reset')
        elif name == 'StorPortLogError':
            self.log.append(self.get(STACK+8))
        elif name == 'StorPortStallExecution':
            if self.hang:
                self.stalls+=1
                check(a==1 and self.stalls<=100, 'bounded slot cancellation')
        elif name != 'StorPortFreeDeviceBase':
            raise ValueError(name)
        u.reg_write(arm.UC_ARM64_REG_X0,result)

    def doorbell(self):
        u = self.u
        desc = bytes(u.mem_read(DMA,32))
        ctl,_,ocs,_,ucd,rsp,prd = st.unpack('<IIIIQII',desc)
        check(self.reg[0x50]+(self.reg[0x54]<<32)==self.bus, 'UTRL address')
        check(self.reg[0x60]==1 and ocs==15 and ucd==self.bus+2048, 'UTRD')
        q = bytes(u.mem_read(DMA+2048,32))
        check(q[0]==1 and q[2]==0, 'UPIU type/LUN')
        n, = st.unpack_from('>I',q,12)
        direction = (ctl>>25)&3
        check(ctl == (0x11000000 | (direction<<25)) and q[1] == (1 | (direction<<5)),
              'UPIU direction')
        check(rsp==0x100080 and prd==0x900000+int(n!=0), 'descriptor lengths')
        if n:
            address, pad, size = st.unpack('<QII',u.mem_read(DMA+2048+576,16))
            check((address,pad,size)==(self.bus+4096,0,n-1) and n<=131072,'PRDT')
        op = q[16]
        raw = int.from_bytes(q[18:22],'big')
        blocks = int.from_bytes(q[23:25],'big')
        self.req.append((op,raw,blocks,q[17]))
        rsp = bytearray(64)
        rsp[0] = 0x21
        rsp[3] = q[3]
        if self.hang:
            return
        if op == 0x25:
            check(n==8 and direction==2,'capacity')
            u.mem_write(DMA+4096,P('>II',m.LU-1,512 if self.error=='sector' else 4096))
        elif op in (0x28,0x2a):
            check(n==blocks*4096 and n>0 and raw+blocks<=m.LU,'SCSI count')
            if op==0x2a:
                check(direction==1 and ((not getattr(self,"v2",False) and raw>=m.WINDOW+m.START and
                      raw+blocks<=m.WINDOW+m.START+m.COUNT) or
                      (getattr(self,'v2',False) and
                       ((m.GAP<=raw-m.WINDOW and raw+blocks<=m.WINDOW+m.BOOT-m.GAP) or
                        (raw>=m.WINDOW+m.V2_START and raw+blocks<=m.WINDOW+m.V2_START+m.V2_COUNT)))),'write outside allowed volumes')
                for i in range(blocks):
                    self.cache[raw+i]=bytes(u.mem_read(DMA+4096+i*PAGE,PAGE))
            else:
                check(direction==2, 'read direction')
                self.backing.seek(raw*4096)
                data = bytearray(self.backing.read(n))
                for i in range(blocks):
                    if raw+i in self.cache:
                        data[i*PAGE:(i+1)*PAGE] = self.cache[raw+i]
                if raw==m.WINDOW-1 and self.error=='seal':
                    data[0]^=1
                u.mem_write(DMA+4096,bytes(data))
        else:
            check(op in (0,0x35) and not n and not direction, 'command allowlist')
        if self.error=='tag':
            rsp[3] ^= 1
        if self.error=='lun':
            rsp[2] = 1
        if self.error=='short':
            rsp[1] |= 0x20
        if self.error=='residual':
            rsp[15] = 1
        if self.error=='medium':
            rsp[6:8] = b'\1\2'
            rsp[11] = 20
            rsp[33] = 18
            rsp[34] = 0x70
            rsp[36] = 3
            rsp[46] = 0x11
        u.mem_write(DMA+2048+64,bytes(rsp))
        self.put(DMA+8,'I',7 if self.error=='ocs' else 0)
        self.reg[0x58] = 0
        self.reg[0x20] = 0x10000 if self.error=='fatal' else 1

    def attach(self):
        rc = self.call(self.find,EXT,0,0,0,CFG,0)
        if rc != 1:
            return False
        check(self.get(CFG+72,'B')==1 and self.get(CFG+97,'B')==1 and
              self.get(CFG+146,'B')==1 and self.get(CFG+212)==8,'BTL limits')
        return bool(self.call(self.init,EXT))

    def io(self, cdb, length=0, flags=0, function=0, lun=0, target=0, path=0,
           irq=True, slot=REQ):
        u=self.u
        buf = bytearray(88)
        st.pack_into('<HBBBBBBBBBBIIIQQ',buf,0,88,function,0,0,path,target,lun,
                     0,0,len(cdb),32,flags,length,30,BUF if length else 0,SENSE)
        buf[72:72+len(cdb)]=cdb
        u.mem_write(slot,bytes(buf))
        u.mem_write(SENSE,bytes(32))
        self.done.clear()
        check(self.call(self.start,EXT,slot)==1,'StartIo')
        if not irq and not self.done:
            return 0
        if not self.done:
            check(self.call(self.isr,EXT)==1,'ISR')
        check(self.done==[slot],('completion count',self.done))
        return self.get(slot+3,'B')


def transfer(op, block, count, flags=0):
    if op in (0x88,0x8a):
        return P('>BBQIH',op,flags,block,count,0)
    if op in (0xa8,0xaa):
        return P('>BBIIH',op,flags,block,count,0)
    return P('>BBIBHB',op,flags,block,0,count,0)


def suite(image, backing):
    pe=pefile.PE(str(m.regular(image)))
    check(pe.FILE_HEADER.Machine==0xaa64 and pe.OPTIONAL_HEADER.Subsystem==1,'ARM64 driver')
    check(pe.OPTIONAL_HEADER.DATA_DIRECTORY[4].Size>0,'expected signed SYS')
    with m.regular(backing,m.LU*m.BS).open('rb') as disk:
        for pci in (False,True):
            a=Mini(pe,disk,pci=pci)
            if pci: a.reg[0] |= 1<<28
            check(a.attach(),'claim and validate')
            check(a.reg[0x24]==(0x71881 if pci else 0x31881),'conditional crypto interrupt')
            check(not any(q[0]==0x2a for q in a.req),'no probe writes')
            check(a.io(bytes.fromhex('120000002400'),36,READ)==1,'INQUIRY')
            check(bytes(a.u.mem_read(BUF+16,8))==b'userdata','identity')
            check(a.io(P('>B5xI2x',0xa0,16),16,READ)==1 and
                  bytes(a.u.mem_read(BUF,16))==P('>I12x',8),'REPORT LUNS')
            check(a.io(b'\x25'+bytes(9),8,READ)==1 and
                  bytes(a.u.mem_read(BUF,8))==P('>II',m.DISK-1,PAGE),'RC10')
            check(a.io(P('>BB8xI2x',0x9e,16,32),32,READ)==1 and
                  bytes(a.u.mem_read(BUF,12))==P('>QI',m.DISK-1,PAGE),'RC16')
            for op in (0x28,0xa8,0x88):
                for lba,n in ((m.START,1),(m.START+m.COUNT-32,32)):
                    data=bytes((i*17+3)%251 for i in range(n*PAGE))
                    a.u.mem_write(BUF,data)
                    check(a.io(transfer(op+2,lba,n,8),len(data),WRITE)==1,'write')
                    check(a.req[-1]==(0x2a,m.WINDOW+lba,n,8),'fixed FUA request')
                    a.u.mem_write(BUF,bytes(len(data)))
                    check(a.io(transfer(op,lba,n),len(data),READ)==1,'read')
                    check(data==bytes(a.u.mem_read(BUF,len(data))),'readback')
            for function in (7,8):
                check(a.io(b'',function=function)==1 and a.req[-1][0]==0x35,'flush')
            for op in (0x35,0x91):
                check(a.io(bytes([op])+bytes(9 if op==0x35 else 15))==1,'sync cache')
            before=len(a.req)
            for kwargs in [dict(lun=i) for i in range(1,8)]+[dict(target=1),dict(path=1)]:
                check(a.io(bytes(6),**kwargs)==8,'other address')
            for fn in (2,9,0x10,0x2d,0x28):
                check(a.io(b'',function=fn)==6,('passthrough',fn))
            for op in (4,0x15,0x3b,0x41,0x42,0x48,0x55,0x89,0x93,0xb5,0xff):
                check(a.io(bytes([op])+bytes(9))==0x84,'raw opcode')
            for lba,n,sz,flags in [(0,1,1,WRITE),(1,1,1,WRITE),(m.START-1,2,2,WRITE),
                  (m.START+m.COUNT-1,2,2,WRITE),(m.DISK-1,1,1,WRITE),
                  (m.DISK,1,1,WRITE),(2**64-1,2,2,WRITE),(m.START,1,1,READ),
                  (m.START,2,1,WRITE),(m.START,33,33,WRITE)]:
                check(a.io(transfer(0x8a,lba,n),sz*PAGE,flags)==0x84,'denied write')
            check(a.io(transfer(0x88,m.DISK,1),PAGE,READ)==0x84,'denied read')
            check(before==len(a.req),'no doorbell for denied requests')
            check(a.call(a.isr,EXT)==0,'spurious IRQ')
            check(a.call(a.ctrl,EXT,1,0)==0 and a.reg[0x60]==0,'stop')
            print('PASS', 'QEMU PCI' if pci else 'K60 ACPI',
                  'claim, 1 disk, read/write 10/12/16, FUA, flush, boundaries, stop')
        for fault in ('allocate','discontinuous','pci-id','seal','sector','busy',
                      'task','firmware','disabled','version','no-link','stale-irq','base',
                      'stale-utrl','stale-utmrl','stale-utmrl-high','stale-utrl-high'):
            a=Mini(pe,disk,error=fault,pci=fault=='pci-id')
            if fault=='base': a.put(RNG,'Q',BAR+4096)
            for name,reg,v in [('busy',0x58,1),('task',0x78,4),('firmware',0x60,1),
                              ('disabled',0x34,0),('version',8,0x210),('no-link',0x30,8),
                              ('stale-irq',0x24,1),('stale-utrl',0x50,1024),
                              ('stale-utmrl',0x70,1024),('stale-utmrl-high',0x74,1),
                              ('stale-utrl-high',0x54,1)]:
                if name==fault:a.reg[reg]=v
            check(not a.attach() and not a.cache,fault)
            if fault not in ('seal','sector'):
                check(not a.mmio,('unexpected I/O',fault))
        for fault in ('mask','mask-stuck'):
            a=Mini(pe,disk,error=fault)
            check(not a.attach() and not a.cache,fault)
            check(bool(a.reg[0x60])==bool(a.reg[0x50])==(fault=='mask-stuck'), 'no detach on busy')
            check(bool(a.log)==(fault=='mask-stuck'),'visible stop failure')
        print('PASS initialization IRQ mask failure and stuck DMA both fail closed')
        for fault in ('tag','lun','short','residual','medium','ocs','fatal'):
            a=Mini(pe,disk)
            check(a.attach(),fault)
            a.error=fault
            a.u.mem_write(BUF,b'x'*4096)
            check(a.io(transfer(0x28,0,1),PAGE,READ)==0x84,fault)
            check(bytes(a.u.mem_read(BUF,PAGE))==b'x'*PAGE,'no failed read copy')
            if fault=='medium':
                check(a.get(SENSE+2,'B')==3 and a.get(SENSE+12,'B')==0x11,'autosense')
            else:
                check(a.io(transfer(0x2a,m.START,1),PAGE,WRITE)==0x11,'fail closed')
        for reg in (0x50,0x54,0x58,0x78):
            a=Mini(pe,disk)
            check(a.attach(),'racing request')
            check(a.io(transfer(0x28,0,1),PAGE,READ,irq=False)==0,'in flight')
            a.reg[reg]=a.reg.get(reg,0)^2
            check(a.call(a.isr,EXT)==1 and a.get(REQ+3,'B')==0x84, 'owner change')
            check(a.io(transfer(0x2a,m.START,1),PAGE,WRITE)==0x11, 'quarantine')
        a=Mini(pe,disk)
        check(a.attach(),'abort')
        a.hang=True
        a.error='abort-ok'
        check(a.io(transfer(0x2a,m.START,1),PAGE,WRITE,irq=False)==0,'abort write')
        check(a.call(a.reset,EXT,0)==1 and a.done==['reset'],'abort complete')
        check(not a.cache and a.reg[0x60]==a.reg[0x50]==a.reg[0x54]==0,'DMA detached')
        check(a.io(transfer(0x2a,m.START,1),PAGE,WRITE)==0x11,'no retry after reset')
        a=Mini(pe,disk)
        check(a.attach(),'reset')
        a.hang=True
        check(a.io(transfer(0x2a,m.START,1),PAGE,WRITE,irq=False)==0,'pending write')
        for n in range(1,8):
            check(a.io(bytes(6),irq=False,slot=REQ+256*n)==0,'buffered SRB')
        check(a.io(bytes(6),slot=REQ+256*8)==5,'full queue')
        check(a.call(a.reset,EXT,0)==0 and a.done[-1]=='reset','stuck doorbell')
        check(a.stalls==100 and a.reg[0x50]==a.bus,'no premature DMA detach')
        check(a.io(transfer(0x2a,m.START,1),PAGE,WRITE)==0x11,'no replay')
        check(not a.cache and a.reg[0x24]==0,'no outstanding host buffer')
        a=Mini(pe,disk)
        check(a.attach(),'FIFO')
        for cycle in range(3):
            for n in range(8):
                cmd = bytes.fromhex('35000000000000000000') if n==7 else transfer(0x2a,m.START+n,1)
                check(a.io(cmd,0 if n==7 else PAGE,0 if n==7 else WRITE,
                           irq=False,slot=REQ+n*256)==0,'queue')
            for n in range(8):
                check(a.call(a.isr,EXT)==1 and a.done[-1]==REQ+n*256,'FIFO completion')
            check([r[0] for r in a.req[-8:]]==[0x2a]*7+[0x35],'flush ordering')
        print('PASS 17 attach faults, 7 completion faults, 4 ownership races, '
              'stuck slot, successful abort, reset, 3 FIFO cycles')


if __name__ == '__main__':
    suite(Path(sys.argv[1]),Path(sys.argv[2]))
