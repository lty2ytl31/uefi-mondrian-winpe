#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Connect the real ARM64 Turnip WDDM transport to the ARM64 miniport library.
Usage: python3 tests/session.py WORK/bringup VULKAN_FREEDRENO_DLL
OS imports, adapter enumeration and the physical peripherals are simulated.
"""
from pathlib import Path
from struct import pack, unpack, unpack_from, pack_into
import subprocess
import sys
from arm64 import Arm64, X0, base
from first import Model, STATE, CRS, ZAP, SEQ

KBUF, OUTPUT, ARRAY, WHICH, ERR = (base+x for x in (0xe0000,0x100,0x200,0x300,0x400))
ADAPTER, DEVICE, COOKIE = 131, 731, 0x2016
NR = 0x7301


def word(u, addr):
    return unpack('<I',u.mem_read(addr,4))[0]


class Kernel(Model):
    critical = locked = False
    mode = 0
    waited = 0
    completed = 0

    def __init__(self,case):
        super().__init__(case)
        self.call('session',STATE)

    def external(self,u,addr,size,ctx):
        fn = self.calls[addr]
        a = u.reg_read(X0)
        if fn == 'KeInitializeEvent':
            assert self.locked and not u.reg_read(X0+2)
            self.event=a
        elif fn == 'KeWaitForSingleObject':
            assert not self.locked and not self.critical and a==self.event
            budget,=unpack('<q',u.mem_read(u.reg_read(X0+4),8))
            assert -500000<=budget<0
            self.waited+=1
            if self.completed:
                # Resume the waiting thread after running a real completion
                # on its stack. The fake return stub supplies STATUS_SUCCESS.
                from unicorn.arm64_const import UC_ARM64_REG_LR,UC_ARM64_REG_PC
                self.resume=u.reg_read(UC_ARM64_REG_LR)
                stub=base+0x10e000
                self.calls[stub]='resume'
                u.mem_write(stub,pack('<I',0xd65f03c0))
                u.reg_write(UC_ARM64_REG_LR,stub)
                for i,val in enumerate((STATE,*self.completed,1)):u.reg_write(X0+i,val)
                u.reg_write(UC_ARM64_REG_PC,self.exports['finish'])
                return
            ret=0x102
        elif fn == 'KeSetEvent':
            assert self.locked and self.completed and a==self.event
            self.signaled=True
        elif fn == 'resume':
            from unicorn.arm64_const import UC_ARM64_REG_LR
            assert a==1 and self.signaled and not self.locked
            u.reg_write(UC_ARM64_REG_LR,self.resume)
            self.completed=None
        elif fn == 'ExInitializePushLock':
            self.mutex = a
            u.mem_write(a,bytes(8))
        elif fn == 'KeEnterCriticalRegion':
            assert not self.critical
            self.critical = True
        elif fn == 'ExAcquirePushLockExclusiveEx':
            assert self.critical and not self.locked and a == self.mutex
            self.locked = True
        elif fn == 'ExReleasePushLockExclusiveEx':
            assert self.critical and self.locked and a == self.mutex
            self.locked = False
        elif fn == 'KeLeaveCriticalRegion':
            assert self.critical and not self.locked
            self.critical = False
        else:
            return super().external(u,addr,size,ctx)
        u.reg_write(X0,0)

    def packet(self,data):
        self.u.mem_write(KBUF,bytes(data))
        status = self.call('transfer',STATE,KBUF,len(data),self.mode) & 0xffffffff
        assert not self.critical and not self.locked
        return status, self.u.mem_read(KBUF,len(data))


class ICD(Arm64):
    pnp = 'ACPI\\K60G0730\\0'
    corrupt = None
    heap = base+0x8000
    lock = None
    now = 10
    wake = None

    def __init__(self,path,k):
        super().__init__(path)
        self.k = k
        self.seen = []
        symbols = subprocess.check_output(['llvm-nm',path],text=True)
        for line in symbols.splitlines():
            fields = line.split()
            if len(fields)==3 and fields[1] in ('t','T'):
                self.exports[fields[2]] = int(fields[0],16)
        # Windows callbacks, supplied to the normal adapter probe and fd APIs.
        for i,name in enumerate(['query','escape','channel']):
            slot = base+0x10f000+4*i
            assert slot not in self.calls
            self.calls[slot] = name
            self.u.mem_write(slot,pack('<I',0xd65f03c0))
            setattr(self,name,slot)
        self.fd = self.call('fd_wddm_open',self.channel,COOKIE)
        assert self.fd==0x7000

    def external(self,u,addr,size,ctx):
        fn = self.calls[addr]
        a,b,c = [u.reg_read(X0+i) for i in range(3)]
        ret=0
        if fn=='GetModuleHandleW':
            assert bytes(u.mem_read(a,20)).decode('utf-16le')=='gdi32.dll\0'
            ret=1
        elif fn=='GetProcAddress':
            assert a==1 and bytes(u.mem_read(b,64)).split(b'\0')[0]==b'D3DKMTQueryAdapterInfo'
            ret=self.query
        elif fn=='query':
            ha,kind,p,n=unpack('<IIQI',u.mem_read(a,20))
            assert (ha,kind,n)==(ADAPTER,41,24)
            i,typ,out,cap=unpack('<IIQQ',u.mem_read(p,n))
            assert (i,typ,word(u,cap))==(0,1,512)
            raw=(self.pnp+'\0').encode('utf-16le')
            u.mem_write(out,raw)
            u.mem_write(cap,pack('<I',len(raw)//2))
        elif fn=='escape':
            ha,hd,kind,flags,p,n,context=unpack('<IIIIQII',u.mem_read(a,32))
            assert (ha,hd,kind,flags,n,context)==(ADAPTER,DEVICE,0,0,1040,0)
            ret=self.forward(p,n)
        elif fn=='channel':
            assert a==COOKIE and c==1040 and not self.lock
            ret=-1 if self.forward(b,c) else 0
        elif fn=='calloc':
            ret=self.heap
            self.heap+=a*b
            assert a*b and self.heap<base+0x100000
            u.mem_write(ret,bytes(a*b))
        elif fn in ('free','getenv'):
            pass
        elif fn.startswith('AcquireSRWLock'):
            assert not self.lock
            self.lock=a
        elif fn.startswith('ReleaseSRWLock'):
            assert self.lock==a
            self.lock=None
        elif fn=='_errno':
            ret=ERR
        elif fn in ('QueryPerformanceFrequency','QueryPerformanceCounter'):
            u.mem_write(a,pack('<Q',1000000000 if fn=='QueryPerformanceFrequency' else self.now))
            ret=1
        elif fn=='Sleep':
            assert a==1 and not self.lock
            self.now+=1000000
            if self.wake:
                self.wake()
                self.wake=None
        elif fn=='memcmp':
            ret=int(u.mem_read(a,c)!=u.mem_read(b,c))
        else:
            return super().external(u,addr,size,ctx)
        u.reg_write(X0,ret & 0xffffffffffffffff)

    def forward(self,p,n):
        data=self.u.mem_read(p,n)
        magic,nr,size=unpack_from('<III',data)
        assert magic==0x55504754 and n==1040 and size<=1024
        assert not any(data[16+size:])
        tag=(nr,unpack_from('<I',data,20)[0] if nr in (0x40,NR) else 0)
        self.seen.append(tag)
        if nr==0x7302:
            us=word(self.u,p+16+276)
            assert 0<us<=50000
            self.now+=min(1000,us)*1000 if self.k.completed else us*1000
        st,res=self.k.packet(data)
        if self.corrupt and self.corrupt[0]==tag:
            _,off,value=self.corrupt
            if off==-1: return 0
            pack_into('<I',res,off,value)
        self.u.mem_write(p,bytes(res))
        return st

    def probe(self):
        self.seen.clear()
        return self.call('fd_wddm_probe_adapter',self.escape,ADAPTER,DEVICE)

    def create(self,flag=0):
        assert not self.call('drmSyncobjCreate',self.fd,flag,OUTPUT)
        return word(self.u,OUTPUT)

    def op(self,name,*handles,flags=0,error=None,timeout=0):
        self.u.mem_write(ARRAY,pack('<%dI'%len(handles),*handles))
        args=(ARRAY,len(handles))
        if name=='Wait': args+=(timeout,flags,WHICH)
        if name=='Destroy': args=handles
        self.u.mem_write(ERR,bytes(4))
        self.u.mem_write(WHICH,b'\xff'*4)
        rc=self.call('drmSyncobj'+name,self.fd,*args) & 0xffffffff
        assert rc==(0 if error is None else 0xffffffff),(name,rc,word(self.u,ERR))
        if error is not None:
            assert word(self.u,ERR)==error,(name,error,word(self.u,ERR))
            assert word(self.u,WHICH)==0xffffffff
        return word(self.u,WHICH)


def connect(d):
    expected=[(4096,0),(64,1),(64,3),(64,2),(64,6),(64,16),(12,0),(NR,0)]
    assert d.probe() and d.seen==expected,d.seen
    d.pnp='ACPI\\K60G07300'
    assert not d.probe() and not d.seen
    d.pnp=ICD.pnp
    for mode in range(1,6):
        d.k.mode=mode
        assert bool(d.probe())==(mode==5)
    d.k.mode=0
    bad=[(0,0,1),(0,4,1),(0,8,0),(0,12,1),(0,16,2),(0,20,5),(0,28,0),
         (1,24,740),(2,24,0),(3,24,0),(4,24,3),(5,24,0),(6,16,20),
         (6,24,0),(7,16,0),(7,32,0)]
    for i,off,value in bad+[(j,-1,0) for j in range(len(expected))]:
        d.corrupt=expected[i],off,value
        assert not d.probe() and len(d.seen)==i+1,(i,off)
    d.corrupt=None
    for cap,value in [(19,1),(20,0)]:
        assert not d.call('drmGetCap',d.fd,cap,OUTPUT) and word(d.u,OUTPUT)==value
    for off in (-1,0,4,8,12,16,24):
        d.corrupt=(12,0),off,9
        assert d.call('drmGetCap',d.fd,19,OUTPUT) and not word(d.u,OUTPUT)
    d.corrupt=None
    assert d.probe()
    print('Matched the eight ARM64 WDDM requests. Rejected bad PnP, owner, state, version, GPU, GMEM and sync replies.')


def binary(d):
    k=d.k
    a,b=d.create(),d.create(1)
    assert a!=b
    assert d.op('Wait',a,b)==1
    d.op('Wait',a,b,flags=3,error=137)
    d.op('Signal',a,0,error=9)
    d.op('Wait',a,error=137)
    d.op('Signal',a)
    assert d.op('Wait',a,b,flags=1)==0
    d.op('Reset',a,b)
    ticket=k.call('arm',STATE,a)
    assert ticket and not k.call('arm',STATE,a)
    assert d.op('Wait',a,flags=4)==0
    for op in ('Reset','Destroy','Signal'):
        d.op(op,a,error=16)
    assert k.call('finish',STATE,a,ticket,1)
    d.op('Reset',a)
    newer=k.call('arm',STATE,a)
    assert newer>ticket and not k.call('finish',STATE,a,ticket,1)
    d.op('Wait',a,error=137)
    assert k.call('finish',STATE,a,newer,0)
    d.op('Wait',a,error=5)
    d.op('Destroy',a)
    fresh=d.create()
    assert fresh!=a and fresh&63==a&63
    d.op('Wait',a,error=9)
    d.op('Signal',fresh,b)
    d.op('Reset',fresh,a,error=9)
    d.op('Wait',fresh,b,flags=1)
    d.op('Wait',fresh,flags=8,error=22)
    d.op('Reset',*([fresh]*65),error=22)
    all_handles=[fresh,b]+[d.create() for _ in range(62)]
    assert d.call('drmSyncobjCreate',d.fd,0,OUTPUT) and word(d.u,ERR)==28
    d.op('Signal',*all_handles)
    assert d.op('Wait',*all_handles,flags=3)==0
    for h in all_handles: d.op('Destroy',h)
    for off,value in [(16,0),(20,99),(24,65),(28,99),(32,1),(36,1)]:
        raw=bytearray(1040)
        pack_into('<6I',raw,0,0x55504754,NR,276,0,0x3153374b,0)
        pack_into('<I',raw,off,value)
        status,reply=k.packet(raw)
        assert not status and unpack_from('<i',reply,12)[0]==-22
    print('64 binary slots passed. Atomic arrays, stale handles, delayed completion, reset, loss, wait-any and wait-all checked.')


def runtime(d):
    # AAPCS64 x8 is the indirect result location for struct vk_sync_type.
    # Mesa vk_sync.h:38-121,156-161,325-335. Inspect the actual producer.
    typ,obj,wait,dev=[base+i for i in (0x800,0x1000,0x1100,0x2000)]
    d.u.reg_write(X0+8,typ)
    d.call('vk_drm_syncobj_get_type',d.fd)
    size,features=unpack('<QI',d.u.mem_read(typ,12))
    assert size==24 and features & 0x193==0x191,(size,features)
    provider=d.call('util_sync_provider_drm',d.fd)
    assert provider
    # The private vk_device.sync offset depends on the Mesa build. Give
    # the wait helper a synthetic device carrying just this pointer. The
    # timeout and success paths may use only the sync provider.
    d.u.mem_write(dev,pack('<Q',provider)*1024)
    h=d.create()
    d.u.mem_write(obj,pack('<QIII',typ,0,0,h))
    d.u.mem_write(wait,pack('<QQQ',obj,0,0))
    def vk_wait(flags):
        return d.call('vk_drm_syncobj_wait_many',dev,1,wait,flags,0)&0xffffffff
    assert vk_wait(1)==2  # VK_TIMEOUT, not submitted
    ticket=d.k.call('arm',STATE,h)
    assert ticket and not vk_wait(1) and vk_wait(0)==2
    d.call('c23_timespec_get_init')
    assert d.call('os_time_get_nano')==d.now
    d.op('Wait',h,timeout=d.now+1000000,error=137)
    assert d.now==1000010
    before=d.k.waited
    d.op('Wait',h,timeout=d.now+120000000,error=137)
    assert d.k.waited==before+3
    d.k.completed=(h,ticket)
    assert d.op('Wait',h,timeout=d.now+4000000)==0
    assert d.now==122000010 and not d.k.completed and d.k.signaled and not vk_wait(0)
    d.op('Destroy',h)
    print('Mesa vk_sync binary discovery, pending vs complete, deadline and delayed completion passed.')


def render(path,case):
    k=Kernel(case)
    d=ICD(path,k)
    if case=='ok':
        connect(d)
        binary(d)
        runtime(d)
    h=d.create()
    k.call('signal_frame',STATE,h)
    d.op('Wait',h,error=137)
    rc=k.call('start',STATE,0,base,CRS,ZAP,SEQ)&0xffffffff
    report=k.report()
    assert not k.critical and not k.locked
    if case=='ok':
        assert not rc and report['phase']==16 and k.doorbells==[10,12,23,563]
        assert d.op('Wait',h,flags=3)==0
    else:
        assert rc and report['phase']!=16
        d.op('Wait',h,error=5)
    d.op('Destroy',h)
    if not report['released']: assert not k.call('release',STATE,1)
    assert sorted(k.freed)==k.alloc
    print(f'{case}: worker={rc:08x} phase={report["phase"]} doorbells={k.doorbells}')


if __name__=='__main__':
    if not __debug__: sys.exit('Assertions required')
    for case in ('ok','current-acpi','gx-off','pixel','image-timeout','image-smmu'):
        render(Path(sys.argv[2]),case)
