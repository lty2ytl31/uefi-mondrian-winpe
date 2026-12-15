#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the signed SYS through KMDF D0 using simulated owner, RPMh, GCC and GPU."""
from pathlib import Path
from struct import pack, unpack
import sys
import zlib
from uuid import UUID
from unicorn import UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ
from test_driver import Device, X0, IOCTL, OUTPUT, j

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tests'))
from first import Model, SEQ, ZAP, STATE, HIGH, CORE, CC, PDC, MMU, BLOBS
import r2d

RSC, GCC, TOKEN = 100<<20, 0x6000000, 0x7e57
A, B, IRQ = RSC+0x14e0, RSC+0x1780, RSC+0xd04
GUID = UUID('c10b384e-82ef-4019-9180-79d573361023').bytes_le
MAPS = [(CORE,0x40000),(CORE+0x68000,0x37000),(CORE+0x50000,0x10000),
        (PDC,0x10000),(MMU,0x40000)]
GOOD = {'v7','ok','ao-real','v3','floor','drain','reset','removal','irq-only'}
BEFORE = {'revision','denied','revoked','bad-rsc','no-pas','bad-reserved','model',
          'map','oom','alias','slots','invalid-seq','bad-gcc','changed-oem7'}
RAILS = {'bad-address':2,'cap':2,'pll':3,'alpha':3,'version':4,'capacity':4,
         'busy':5,'armed':5,'irq-owned':5,'overlap':6,'stale':8,'lost':1,
         'partial':8,'ahb':8,'ahb-auto':8,'clock-back':9,'unlock':3,'bus-off':7,'pll-open':3}
# engine.c:start_cx reports DWORD indices, not byte offsets.
BUSY_REG = {
    'ao-wdog': (0,0x23b06,0xff00003e), 'ao-fence': (0,0x23b06,0xff000037),
    'ao-ahb': (0,0x23b06,0xff00001f), 'ao-zero': (0,0x23b06,0),
    'ao-unexpected': (0,0x23b06,0xff00007f),
    'cfg-race': (3,0x20401,0), 'cx-on': (0,0x26417,1<<31),
    'running': (0,0x1f800,0), 'hfi-live': (0,0x1f980,1),
    'gx-running': (0,0x1f8d0,0), 'rscc-live': (1,0x101,1),
}
CONTROL={'probe-v7':0x002b0406,'probe-irq':0x002f0406,'probe-off':0x403,'probe-bypass':0x2,
         'probe-noreport':0x404,'probe-exid':0x40a,'probe-global':0x406}
PROBES={**dict.fromkeys(CONTROL,3),'probe-v7':9,'probe-irq':9,'probe':9,'probe-id':1,'probe-bank':2,'probe-gmu':3,'probe-route':6,'probe-fault':7}
CORE_FAIL = {'v7-partial':6,'v7-gfsr':8,'v7-cb':8,'v7-drift':8,'v7-id':6,'real-irq':6,**dict.fromkeys(PROBES,6),**dict.fromkeys(BUSY_REG,5),'clock':4,'gx-off':10,'auth':13,'no-hold':10,'cm3':8,
             'smmu-fault':8,'no-fence':10,'no-write':15,'bad-ack':12,'foreign':6,
             'prior-wdog':8,'cm3-irq':8,'ahb-irq':8,'gx-drop':8,'link-drop':8,
             'fence-irq':8,'late-wdog':8,'pll-drop':8,'ahb-drop':8,
             'no-blit':18,'partial-image':18,'pixel':18,'old-tag':14,'hdr':17,'tail':17,
             'padding':17,'early-image':14,'image-timeout':10,'image-stale':14,
             'image-rptr':14,'image-gx':8,'image-smmu':8,'image-cp':8}


class Power(Device):
    def __init__(self, case):
        super().__init__(case)
        self.maps, self.writes, self.events = [], [], []
        self.triggered = self.complete = self.lost = self.drained = False
        self.scm = self.published = 0
        self.ready = False
        self.u.mem_map(STATE,0x40000)
        self.u.mem_map(RSC,0x10000)
        self.u.mem_map(GCC,0x200000)
        m = self.gpu = Model.__new__(Model)
        m.u, m.calls = self.u, self.calls
        m.peripherals(case.removeprefix('probe-') if case!='probe-route' else 'foreign')
        if case in CONTROL: m.set(MMU,CONTROL[case])
        if case.startswith('v7') or case=='probe-v7':
            m.set(MMU,0x002b0406)
            m.set(MMU+0x20,0x4c017e18 ^ int(case=='v7-id'))
        if case=='v7-partial':
            def partial(u,access,addr,size,value,ctx):
                if value&1: m.set(MMU+0x48,1)
            at=MMU+0x21000
            self.u.hook_add(UC_HOOK_MEM_WRITE,partial,begin=at,end=at)
        if case=='real-irq': m.set(MMU,0x002f0406)
        if case=='probe-global': m.set(MMU+0x48,1)
        if case=='probe-id': m.set(MMU+0x24,0xffffffff)
        if case=='probe-gmu': m.set(MMU+0x820,0x80000405)
        if case.startswith('ao-') or case.startswith('probe'):
            self.ao_reads=0
            def ao_read(u,access,at,size,val,ctx):
                if not self.ao_reads:
                    assert m.word(at)==0xffffffff
                self.ao_reads+=1
                m.set(at,BUSY_REG[case][2] if case in BUSY_REG else 0xff00003f)
            at=CORE+4*0x23b06
            self.u.hook_add(UC_HOOK_MEM_READ,ao_read,begin=at,end=at)
        if case=='cx-on': m.set(CC+0x905c,1<<31)
        if case=='hfi-live': m.set(CORE+4*0x1f980,1)
        if case=='rscc-live': m.set(CORE+0x50000+4*0x101,1)
        if case=='cfg-race':
            self.cfg_reads=0
            def race(u,access,at,size,val,ctx):
                self.cfg_reads+=1
                # Initial, enabled, two PLL checks with two samples each.
                if self.cfg_reads==7: m.set(at,0)
            self.u.hook_add(UC_HOOK_MEM_READ,race,begin=GCC+0x81004,end=GCC+0x81004)
        self.wait = A+(0x20 if case=='v3' else 0x10)
        self.cmd = A+(0x34 if case=='v3' else 0x30)
        self.stride = 24 if case=='v3' else 20
        self.idle = self.wait+8
        self.vote = (3 if case=='floor' else 2,2)
        m.set(GCC,{'pll':0,'pll-open':0xffffffff}.get(case,1<<31))
        m.set(GCC+16,31)
        m.set(GCC+20,0x4001 if case=='alpha' else 0x4000)
        m.set(GCC+0x81004,{'ahb':1<<31,'ahb-auto':0x80000002,'bus-off':0xffffffff}.get(case,0))
        m.set(RSC,{'v3':0x30000,'version':0x20600}.get(case,0x20700))
        m.set(RSC+12,(16<<27) | ((7 if case=='capacity' else 8)<<12))
        m.set(self.idle,int(case!='busy'))
        m.set(self.idle+0x2a0,1)
        if case=='armed':
            m.set(self.idle+4,1)
        if case=='irq-owned':
            m.set(IRQ-4,8)
        if case=='overlap':
            m.set(self.idle+0x2a0+4,2)
            m.set(self.cmd+0x2a0+self.stride+4,0x30008)
        if case=='stale':
            m.set(IRQ,8)
            for i in range(2):
                m.set(self.cmd+i*self.stride+12,0x10100)
        for at,size in ((RSC,0x10000),(GCC,0x200000),(CORE,0xe0000),(PDC,0x10000)):
            self.u.hook_add(UC_HOOK_MEM_WRITE,self.write,begin=at,end=at+size-1)
        self.u.hook_add(UC_HOOK_MEM_READ,self.read,begin=self.idle,end=self.idle)

    def write(self,u,access,at,size,val,_):
        assert 'acquire' in self.events and 'recover' not in self.events
        assert not self.lost and len(self.maps)==5 and (len(self.gpu.alloc)==12 or getattr(self,"active",False))
        self.writes.append((at,val))
        m = self.gpu
        if at==CORE+4*0x807 and val==23 and self.mode=='pll-drop': m.set(GCC,0)
        if at==CORE+4*0x807 and val==r2d.END and self.mode=='ahb-drop':
            m.set(GCC+0x81004,0x80000003)
        if RSC <= at < RSC+0x10000:
            assert not self.ready and size==4
            if at == IRQ+4:
                assert val==8
                m.set(IRQ,m.word(IRQ)&~8)
                return
            valid = [self.wait,self.wait+4,self.wait+12]
            valid += [self.cmd+i*self.stride+j for i in range(2) for j in (0,4,8)]
            assert at in valid
            if at == self.wait+4 and val == 0x1010000:
                assert not self.triggered and m.word(IRQ)&8==0
                self.triggered = True
                assert m.word(self.wait)==3 and m.word(self.wait+12)==3
                for i in range(2):
                    assert unpack('<3I',u.mem_read(self.cmd+i*self.stride,12)) == (
                        0x10108,0x30004+i*4,self.vote[i])
                if self.mode != 'stale':
                    m.set(self.idle,int(self.mode=='irq-only'))
                if self.mode == 'irq-only':
                    self.ack()
                if self.mode == 'lost':
                    self.lost = True
            return
        assert self.complete and m.word(self.idle)==1
        if GCC <= at < GCC+0x200000:
            assert at-GCC in (0x81004,0x62000,0x81010,0x81018)
            if not self.ready:
                assert at==GCC+0x81004 and val&1
                assert not m.word(self.wait+12) and not m.word(self.wait+4)
                self.ready = True
                if self.mode == 'unlock':
                    m.set(GCC,0)
        else:
            assert self.ready and any(a<=at<=a+n-size for a,n in MAPS)

    def ack(self):
        m = self.gpu
        m.set(self.idle,1)
        m.set(IRQ,8)
        m.set(self.cmd+12,0x10100)
        m.set(self.cmd+self.stride+12,0x100 if self.mode=='partial' else 0x10100)
        self.complete = self.mode!='partial'

    def read(self,u,access,at,size,value,_):
        if self.triggered and not self.complete and self.mode not in ('stale','partial'):
            assert self.gpu.word(at) == 0
        if self.mode == 'partial' and self.triggered:
            assert not self.ready

    def query(self,out):
        # The framework already took one reference before returning this interface.
        self.u.mem_write(out,pack('<HH4xQ',72,1 if self.mode=='revision' else 2,TOKEN))
        for i,key in enumerate(('reference','deref','acquire','live','recover','stopped','release')):
            self.hook(out+16+8*i,key)
        self.events.append('query')

    def grant(self,p):
        case = self.mode
        slots = [0,1,2,3,4,0 if case=='slots' else 5]
        self.u.mem_write(p,pack('<9I',0 if case=='model' else 0x07030002,
                                 0 if case=='invalid-seq' else SEQ,*slots,1))
        self.u.mem_write(p+36,pack('<6I',0x3000c if case=='bad-address' else 0x30004,
                                    3 if case=='floor' else 0,3,0x30008,0,1 if case=='cap' else 2))
        self.u.mem_write(p+64,pack('<6Q',RSC,0x17a00000 if case=='bad-rsc' else 0x17a20000,
                                    0x10000,GCC,0x100000,0x2000 if case=='bad-gcc' else 0x1f4200))
        self.u.mem_write(p+112,pack('<QI',TOKEN,64))
        for i,key in enumerate(('pas-ready','publish','scm')):
            self.hook(p+128+8*i,key)
        self.u.mem_write(p+176,pack('<2Q',0x80860000,0x20000))
        self.u.mem_write(p+152,pack('<3Q',ZAP,0x8b91a000,4096 if case=='bad-reserved' else 8192))

    def fn(self,u,pc,sz,ctx):
        name,case,m = self.calls[pc],self.mode,self.gpu
        a,b,c,d,e,f,g = [u.reg_read(X0+i) for i in range(7)]
        ret = 0
        if name == 131:
            assert a==42 and b==123 and e==72 and f==2 and not g
            guid=bytes(u.mem_read(c,16))
            if case in PROBES and guid==GUID:
                ret=0xc00000bb
            else:
                assert guid==(GUID[:-1]+bytes([36]) if case in PROBES else GUID)
                self.query(d)
        elif name == 'ExGetSystemFirmwareTable' and case=='changed-oem7' and self.events:
            super().fn(u,pc,sz,ctx)
            # A different valid DB version with updated payload CRC and ACPI sum.
            data = u.mem_read(c,2048)
            data[48:52] = pack('<I',2)
            data[40:44] = pack('<I',zlib.crc32(data[48:]))
            data[9] = (data[9]-sum(data))&255
            assert not sum(data)%256
            u.mem_write(c,bytes(data))
            return
        elif name == 'MmMapIoSpaceEx':
            assert case!='changed-oem7'
            assert (a,b)==MAPS[len(self.maps)] and c==0x204
            if case!='map' or len(self.maps)!=3:
                self.maps.append((a,b))
                ret = a
        elif name == 'MmUnmapIoSpace':
            assert not self.writes or self.drained
            assert self.maps.pop()==(a,b)
        elif name in ('MmAllocateContiguousMemorySpecifyCache','MmGetPhysicalAddress',
                      'MmFreeContiguousMemorySpecifyCache','KeQueryInterruptTimePrecise',
                      'KeDelayExecutionThread','KeStallExecutionProcessor'):
            if name=='MmFreeContiguousMemorySpecifyCache':
                assert not self.maps and (not self.writes or self.drained)
            if name=='KeStallExecutionProcessor':
                if self.triggered and not self.complete:
                    if case!='stale':
                        self.ack()
                    if case in ('partial','stale'):
                        m.time += 50000
                if case=='clock-back':
                    m.time = -1
            return m.external(u,pc,sz,ctx)
        elif name in ('acquire','live','recover','stopped','release','deref',
                      'pas-ready','publish','scm','reference'):
            assert a==TOKEN and 'deref' not in self.events
            if name=='live':
                ret=int(not self.lost and case!='revoked')
            elif name=='pas-ready':
                ret=int(case=='no-pas')
            elif name=='acquire':
                assert c==192
                self.events.append(name)
                if case=='denied':
                    ret=0xc0000022
                else:
                    self.grant(b)
            elif name=='publish':
                addr,pa,n=unpack('<3Q',u.mem_read(b,24))
                assert c<=n and m.doorbells==[10]
                if self.published==0:
                    assert (addr,pa,n)==(m.alloc[11][0],m.alloc[11][0]+HIGH,4096)
                else:
                    assert self.published==1 and self.scm==2
                    assert (addr,pa,n)==(ZAP,0x8b91a000,8192)
                    assert u.mem_read(addr,2236)==BLOBS[4]
                self.published+=1
            elif name=='scm':
                sequence=[(0x42000201,130,(13,m.alloc[11][0]+HIGH,0)),
                          (0x42000202,3,(13,0x8b91a000,4096)),(0x42000205,1,(13,0,0))]
                assert (b,c,unpack('<3Q',u.mem_read(d,24)))==sequence[self.scm]
                assert m.doorbells==[10] and self.published==(2 if self.scm==2 else 1)
                self.scm+=1
                m.set(STATE+20,self.scm)
                u.mem_write(e,bytes(4))
                u.mem_write(f,pack('<q',-1 if case=='auth' and self.scm==3 else 0))
            elif name=='recover':
                assert self.writes and not m.freed and 'recover' not in self.events
                if case in GOOD and case!='removal':
                    assert not m.hold
                self.events.append(name)
                self.drained=case not in ('drain','reset')
                if case=='reset':
                    ret=0xc0000185
            elif name=='stopped':
                assert 'recover' in self.events
                ret=int(self.drained)
            elif name in ('release','deref'):
                assert not self.maps and sorted(m.freed)==m.alloc
                self.events.append(name)
            else:
                raise AssertionError(name)
        else:
            return super().fn(u,pc,sz,ctx)
        u.reg_write(X0,ret)

    def verify(self):
        mode,m=self.mode,self.gpu
        assert not self.call('DriverEntry',1,2)
        assert not self.call('K60Add',1,2)
        assert not self.call('K60Prepare',123,2,1)
        assert self.hashes==6 and not self.maps and not self.writes
        assert not self.call('K60D0Entry',123,0)
        assert self.call('K60D0Entry',123,0)==0xc0000184
        self.call('K60Request',10,11,80,0,IOCTL)
        assert self.reply==(0,80)
        wire=bytes(self.u.mem_read(OUTPUT,80))
        status=unpack('<20I',wire)
        state,code,step,rail,writes,phase,fault,accepted,engine,fence=status[10:]
        if mode in ('v7-partial','v7-gfsr','v7-cb','v7-drift'):
            self.call('K60Request',10,11,48,0,IOCTL+16)
            row=unpack('<12I',self.u.mem_read(OUTPUT,48))
            off,value={'v7-partial':(0x48,1),'v7-gfsr':(0x48,1),'v7-cb':(0x20058,2),'v7-drift':(0,0x002b0402)}[mode]
            assert row[2:5]==(4,0x10000000|off,value),row
            assert not self.scm and not m.doorbells and not fence
        if mode=='v7-partial':
            assert m.smmu and not m.hfi and MMU+0x20000 not in m.smmu
        if mode=='v7-id': assert not m.smmu
        if mode=='v7':
            assert m.word(MMU)==0x002b0406 and m.smmu
            for bank in (0,1): assert m.word(MMU+0x20000+bank*4096)&0x41==1
        if mode.startswith('ao-') or mode.startswith('probe'):
            assert self.ao_reads
        if mode in BUSY_REG or mode in PROBES:
            assert 'release' in self.events and not self.maps
            self.call('K60Request',10,11,32,0,IOCTL+16)
            assert self.reply==(0,32)
            diag=unpack('<8I',self.u.mem_read(OUTPUT,32))
            assert diag[0]==status[0] and diag[6:]==(11,0),diag
            if mode in PROBES:
                assert diag[2:4]==(4,PROBES[mode]) and (diag[4]==0)==(PROBES[mode]==9),diag
                self.call('K60Request',10,11,48,0,IOCTL+16)
                assert self.reply==(0,48)
                ext=unpack('<12I',self.u.mem_read(OUTPUT,48))
                assert ext[:8]==diag
                if mode in CONTROL:
                    assert ext[8]==CONTROL[mode] and ext[9]==m.word(MMU+0x20)
                    assert ext[10]==int(mode=='probe-global')
                    assert diag[4]==(0 if mode in ('probe-irq','probe-v7') else 11 if mode=='probe-global' else 7),ext
            if mode in BUSY_REG:
                assert phase==2 and fault==5 and diag[2:5]==BUSY_REG[mode],(mode,phase,fault,diag)
                assert not m.smmu and not self.scm and not m.doorbells
        print(f'{mode:14} state={state} st={code:08x} rails={step}/{rail} writes={writes} '
              f'phase={phase}/{fault} HFI={accepted} PAS={self.scm} fence={fence}',flush=True)
        assert status[2:5]==(0,7,3) and status[8:10]==(0,1)
        assert fence==(mode in GOOD) and bool(code)==(not fence)
        if mode in GOOD:
            assert state==6 and step==11 and not rail and writes and phase==16 and not fault
            assert accepted==5 and engine and m.hfi==[4,3,14,30,10] and m.doorbells==r2d.BELLS
            assert not m.hold and self.scm==3 and self.published==2 and self.hashes==12
            assert len(m.alloc)==12 and not m.freed and self.events==['query','acquire']
            assert m.word(self.idle)==1 and m.word(IRQ)==0 and not m.word(self.wait+12)
        elif mode in BEFORE:
            assert not self.writes and not step and not engine and not m.hfi
            assert state=={'revision':3,'denied':4,'revoked':4,'bad-rsc':4,
                          'bad-gcc':4,'model':4}.get(mode,5)
        elif mode in RAILS:
            assert state==5 and rail==RAILS[mode] and not phase and not engine
            assert not m.smmu and not m.hfi and not self.scm
            assert bool(writes)==(mode in ('lost','stale','partial','ahb','ahb-auto','clock-back','unlock','bus-off'))
            if mode in ('lost','stale','partial'):
                assert self.triggered and not self.ready
            assert all(at>=GCC for at,_ in self.writes)
        else:
            assert state==5 and step==11 and writes and fault==CORE_FAIL[mode]
            assert rail==(3 if mode in ('pll-drop','ahb-drop') else 0)
            if mode in PROBES or mode=="real-irq":
                assert phase==3 and not m.smmu and not self.scm and not m.doorbells
            if mode=='prior-wdog':
                assert not m.smmu
            if mode in ('prior-wdog','ahb-irq','cm3-irq'):
                assert not self.scm and not m.doorbells
            if mode in ('gx-drop','link-drop'):
                assert not self.scm and m.doorbells==[10]
            if mode in ('fence-irq','early-image','pll-drop'):
                assert self.scm==3 and m.doorbells==[10,12,23] and not fence
            if phase>=14 and mode!='early-image':
                assert self.scm==3 and m.doorbells==r2d.BELLS and not fence
        count=len(self.writes)
        self.call('K60Request',10,11,r2d.FRAME_BYTES,0,IOCTL+4)
        if mode in GOOD:
            assert self.reply==(0,r2d.FRAME_BYTES)
            frame=bytes(self.u.mem_read(OUTPUT,r2d.FRAME_BYTES))
            r2d.validate(frame,m.pixels,SEQ)
            if mode=='ok':
                (j/'checks/initialized.frame').write_bytes(frame)
                (j/'checks/initialized.pm4').write_bytes(m.packets)
            # Prove that the readback no longer aliases DMA storage.
            self.u.mem_write(m.alloc[8][0]+256,b'xxxx')
            self.call('K60Request',10,11,r2d.FRAME_BYTES,0,IOCTL+4)
            assert self.reply==(0,r2d.FRAME_BYTES) and self.u.mem_read(OUTPUT,len(frame))==frame
        else:
            assert self.reply==(0xc00000a3,0)
        assert len(self.writes)==count
        if mode in ('ok','stale'):
            (j/'checks'/('initialized.status' if mode=='ok' else 'failed.status')).write_bytes(wire)
        if mode=='removal':
            self.lost=True
            self.call('K60Request',10,11,r2d.FRAME_BYTES,0,IOCTL+4)
            assert self.reply==(0xc00000a3,0)
            self.call('K60Request',10,11,80,0,IOCTL)
            assert self.reply==(0xc00000a3,0)
        rc=self.call('K60D0Exit',123,3)
        self.call('K60Request',10,11,r2d.FRAME_BYTES,0,IOCTL+4)
        assert self.reply==(0xc00000a3,0)
        if mode in ('drain','reset'):
            assert rc&0x80000000 and self.maps and not m.freed
            assert self.call('K60D0Entry',123,0)==0xc0000184
            assert self.call('K60Release',123,1)&0x80000000 and not m.freed
            assert self.events==['query','acquire','recover']
            self.drained=True
            if mode=='reset':
                # The provider did not accept reset. Never release on a later
                # bare stopped indication. This simulated machine ends here.
                assert self.call('K60Release',123,1)&0x80000000 and not m.freed
                return
        else:
            assert not rc
        self.call('K60Request',10,11,80,0,IOCTL)
        assert self.reply==(0xc00000a3,0)
        assert not self.call('K60Release',123,1)
        assert not self.alloc and not self.maps and sorted(m.freed)==m.alloc
        expected=['query']
        if mode!='revision':
            expected.append('acquire')
            if self.writes:
                expected.append('recover')
            if mode!='denied':
                expected.append('release')
        assert self.events==expected+['deref'],self.events


if __name__ == '__main__':
    cases=sorted(GOOD)+sorted(BEFORE)+list(RAILS)+list(CORE_FAIL)
    for case in cases:
        Power(case).verify()
    print(len(cases),'signed SYS scenarios passed. All board and GPU responses simulated.')
