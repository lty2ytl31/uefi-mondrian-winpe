# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise ARM64 UFS command filters and firmware DMA handoff without hardware."""
from pathlib import Path
import runpy,struct,pefile
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X0 as X0, UC_ARM64_REG_X30 as LR, UC_ARM64_REG_PC as PC
assert __debug__
env=runpy.run_path('scripts/test-winpe-ddr16.py')
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
end=env['END']
def load(name):
    dll=next(root.rglob('DEBUG/'+name+'.dll'))
    a=env['Arm'](dll)
    a.write(env['BASE'],pefile.PE(str(dll)).get_memory_mapped_image(ImageBase=env['BASE']))
    return a
def call(name,*args):
    a.uc.reg_write(LR,end)
    a.run(a.addr[name],end,*args)
    return a.arg(0)
def ret(value=0):
    a.uc.reg_write(X0,value)
    a.uc.reg_write(PC,a.uc.reg_read(LR))
a=load('UfsPassThruDxe')
pkt,cdb=0x300000,0x301000
limit=3115520+81920+256+81920+4096+461*262144
for lun,op,start,n,expected in [
    (0,0x28,3115520,1,1),(0,0x28,limit-1,1,1),(0,0x28,limit-1,2,0),
    (0,0x28,3115519,2,0),(0,0x28,0,1,0),(0,0x28,124212223,1,0),
    (0,0x28,0xffffffff,2,0),(0,0x28,3115520,0,0),(1024,0x28,330539,4,0),
    (0,0x2a,3115520,1,0),(0,0x88,3115520,1,0),(0,0x28,3115520,256,1)]:
    a.write(pkt,bytes(80))
    a.ptr(pkt+8,0x310000);a.ptr(pkt+32,cdb)
    a.ptr(pkt+40,n*4096)
    a.write(pkt+48,bytes([10,0]))
    a.write(cdb,struct.pack('>BBIBHB',op,0,start,0,n,0))
    assert call('K60PublicRead',lun,pkt)==expected,(lun,op,start,n)
print('PASS 12 LU0/LU4 public CDB allow/deny cases')
a.ptr(a.addr['mK60Ufs'],0x310000)
a.write(0x310000,bytes([255])*4096)
seen=[]
def command(mu,pc,size,data):
    p=a.arg(2)
    c=a.read(int.from_bytes(a.read(p+32,8),'little'),10)
    # LTO can omit the constant NULL event argument on this synchronous path.
    assert a.arg(0)==0x310000 and c[0]==40 and a.read(p+48,2)==bytes([10,0])
    seen.append((a.arg(1),int.from_bytes(c[2:6],'big'),int.from_bytes(c[7:9],'big')))
    ret()
pc=a.addr['UfsExecScsiCmds']
a.uc.hook_add(uc.UC_HOOK_CODE,command,begin=pc,end=pc)
for lun,lba,n,ok in [(0,1,1,1),(0,2,2,1),(0,124212217,2,1),(0,124212223,1,1),
                     (0,3,2,0),(0,4,1,0),(1,1,1,0),(4,1,5,1),(4,713727,1,1),
                     (4,5126,16,1),(4,330539,4,1),(4,427818,2,0),(4,330538,2,0),
                     (4,456747,1,0),(4,713727,2,0),(4,330539,17,0)]:
    seen.clear()
    assert (call('K60MetadataRead',lun,lba,n,0x320000)==0)==bool(ok)
    assert seen==([(lun,lba,n)] if ok else [])
print('PASS 16 private reader windows, no writes')
for case in ('idle','late','stuck','task','readback'):
    a=load('MondrianUfsDxe')
    base=0x1d84000
    a.write(a.addr['mOwnsQueues'],bytes([1]))
    a.ptr(a.addr['gBS'],0x310000)
    a.ptr(0x310000+248,0x320000)
    regs={0x58:int(case in ('late','stuck')),0x78:int(case=='task'),
          0x60:1,0x80:1,0x50:0xa4000000,0x70:0xa4100000}
    wait=[]
    def mmio(mu,pc,size,data):
        off=a.arg(0)-base
        if pc==0x320000:
            wait.append(a.arg(0))
            if case=='late' and len(wait)==4:regs[0x58]=0
            return ret()
        if pc==a.addr['MmioRead32']: return ret(regs.get(off,0))
        if off in (0x50,0x54,0x70,0x74):
            assert not any(regs[r] for r in (0x58,0x78,0x60,0x80))
        if case!='readback' or off!=0x50:regs[off]=a.arg(1)
        ret(a.arg(1))
    for pc in (a.addr['MmioRead32'],a.addr['MmioWrite32'],0x320000):
        a.uc.hook_add(uc.UC_HOOK_CODE,mmio,begin=pc,end=pc)
    call('StopHostLists',0,0)
    assert a.read(a.addr['mDrained'],1)==bytes([int(case in ('idle','late'))])
    assert a.read(a.addr['mSealed'],1)==bytes([1]) and len(wait)<=2000
    if case in ('task','stuck'): assert regs[0x50] and regs[0x70]
    print('PASS UFS DMA handoff',case,len(wait),'polls')
    a.ptr(0x300000,1)
    assert call('WriteRegister',0,2,0x58,1,0x300000)==0x800000000000000f
# Exercise the second gate with an in-memory UTP command and mock doorbell.
a=load('MondrianUfsDxe')
tr,up,value=0x310000,0x311000,0x312000
a.write(a.addr['mCommonBuffers'],struct.pack('<QQ',tr,2))
a.ptr(tr,2<<25)
a.ptr(tr+16,up)
a.ptr(value,1)
sent=[]
def register(mu,pc,size,data):
    if pc==a.addr['MmioRead32']:return ret(tr if a.arg(0)==base+0x50 else 0)
    if pc==a.addr['MmioWrite32']:sent.append((a.arg(0)-base,a.arg(1)))
    ret()
for fn in ('MmioRead32','MmioWrite32','DebugPrint','DebugPrintLevelEnabled'):
    if fn in a.addr:
        pc=a.addr[fn]
        a.uc.hook_add(uc.UC_HOOK_CODE,register,begin=pc,end=pc)
tests=[(0,40,3115520,1,4096,1),(0,40,limit-1,2,8192,0),(0,40,124212223,1,4096,1),
       (4,40,330539,16,65536,1),(4,40,456747,1,4096,0),(4,40,1,5,20480,1),
       (0,40,3115520,2,4096,0),(2,40,1,1,4096,0),(0,136,3115520,1,4096,0)]
for lun in (0,1,4,7):
    for lba in (0,1,3115520,124212223):
        tests.append((lun,42,lba,1,4096,0))
for lun,op,lba,n,length,allowed in tests:
    a.write(up,bytes([1,65,lun])+bytes(9)+struct.pack('>IBBIBHB',length,op,0,lba,0,n,0)+bytes(6))
    sent.clear()
    status=call('WriteRegister',0,2,0x58,1,value)
    assert bool(status)==(not allowed) and sent==([(0x58,1)] if allowed else []),(lun,op,lba,status,sent)
print('PASS',len(tests),'linked HCI doorbell tests including 16 forbidden writes')
# Test the linked DXE gate up to its first timer operation. A failing handoff
# must return before timer shutdown or memory-map termination, even on retry.
for case in ('undrained','null','lookup-error','drained','no-host'):
    a=load('DxeCore')
    has_wifi='mK60PerfGuid' in a.addr
    trace=[]
    timer=0x317000
    a.ptr(a.addr['gTimer'],timer)
    a.ptr(timer+8,timer+0x100)
    def gate(mu,pc,size,data):
        if pc==a.addr['CoreNotifySignalList']:
            trace.append('notify')
            return ret()
        if pc==a.addr['CoreLocateProtocol']:
            if has_wifi and a.arg(0)==a.addr['mK60PerfGuid']:
                if case=='no-host':return ret(0x800000000000000e)
                a.ptr(a.arg(2),timer+0x200)
                return ret()
            assert a.arg(0)==a.addr['mK60DrainGuid']
            trace.append('check')
            if case=='no-host':return ret(0x800000000000000e)
            if case=='lookup-error':return ret(0x8000000000000002)
            if case!='null':
                a.ptr(a.arg(2),timer+0x80)
                a.ptr(timer+0x80,int(case=='drained'))
            return ret()
        trace.append('timer')
        mu.reg_write(PC,end)
    for pc in (a.addr['CoreNotifySignalList'],a.addr['CoreLocateProtocol'],timer+0x100):
        a.uc.hook_add(uc.UC_HOOK_CODE,gate,begin=pc,end=pc)
    if has_wifi and case=='drained':
        a.ptr(timer+0x200+472,1)
        for key in (121,122):
            assert call('CoreExitBootServices',0,key)==0x8000000000000007 and trace==[]
        a.ptr(timer+0x200+472,0)
        print('PASS dirty Wi-Fi DRV2 blocks EBS before UFS drain, including retry')
    status=call('CoreExitBootServices',0,123)
    if case in ('drained','no-host'):
        assert trace==['notify','check','timer']
    else:
        assert status==0x8000000000000007 and trace==['notify','check']
        assert call('CoreExitBootServices',0,124)==status and trace==['notify','check','check']
    print('PASS EBS gate',case,trace)
# Optional regular files built by drivers/k60-ufs/tests/versioned.py.
import sys
if len(sys.argv)>1:
    from pathlib import Path
    for version,view,rollback in [(1,0,0),(1,1,0),(2,0,0),(2,1,0),(2,0,1),(2,0,2)]:
        path=Path(sys.argv[1])/('model%d.lun'%version)
        assert not path.is_symlink() and path.is_file()
        a=load('MondrianUfsDxe')
        bs,scsi,node,path0,meta,driver=range(0x310000,0x316000,4096)
        a.ptr(a.addr['gBS'],bs)
        a.ptr(a.addr['mController'],driver)
        a.ptr(scsi,scsi+0x300)
        a.ptr(scsi+0x308,8)
        a.ptr(scsi+24,bs+0x900)
        a.ptr(meta,bs+0x904)
        a.write(node,bytes([3,25,6,0,0,0]))
        a.write(path0,bytes([1,4,20,0])+a.read(a.addr['gSiliciumMondrianUfsControllerGuid'],16)+bytes([127,255,4,0]))
        freed=[];installed=[];alloc=[]
        def dispatch(mu,pc,size,data):
            arg=a.arg
            if pc==a.addr['SendReadCommand']:
                cmd=a.read(arg(1),10)
                if cmd[0]==37:
                    a.write(arg(3),struct.pack('>II',124212223,4096))
                    return ret()
                assert cmd[0]==40
                block=int.from_bytes(cmd[2:6],'big')
                length=int.from_bytes(cmd[7:9],'big')
                assert 3115520<=block and block+length<=limit
                disk.seek(block*4096)
                a.write(arg(3),disk.read(length*4096))
            elif pc==bs+0x904:
                assert not arg(0) and (arg(1) in (1,2,124212217,124212223))
                disk.seek(arg(1)*4096)
                a.write(arg(3),disk.read(arg(2)*4096))
            elif pc==bs+0x900: a.ptr(arg(3),node)
            elif pc==a.addr['InternalAllocatePool']:
                alloc.append(0x360000+4096*len(alloc))
                return ret(alloc[-1])
            elif pc==a.addr['FreePool']: freed.append(arg(0))
            elif pc==bs+0x400+152:
                addr=path0 if arg(1)==a.addr['gEfiDevicePathProtocolGuid'] else meta
                a.ptr(arg(2),addr)
            elif pc==bs+0x400+40: a.ptr(arg(3),0x380000)
            elif pc==bs+0x400+328:
                installed.append(arg(4))
                a.ptr(arg(0),0x311111)
            elif pc==bs+0x400+280 and rollback:return ret(0x8000000000000007)
            elif pc==bs+0x400+336 and rollback==2:return ret(0x800000000000000f)
            ret()
        hooks=[bs+0x900,bs+0x904]+[a.addr[n] for n in ('FreePool','SendReadCommand','DebugPrint','InternalAllocatePool','FreePages')]
        for off in (40,152,280,328,336):
            a.ptr(bs+off,bs+0x400+off)
            hooks.append(bs+0x400+off)
        for pc in hooks:a.uc.hook_add(uc.UC_HOOK_CODE,dispatch,begin=pc,end=pc)
        with path.open('rb') as disk: status=call('CreateDisk',driver,scsi,scsi+0x100,0,view)
        assert bool(status)==bool(rollback or (version==2 and view))
        if version==2 and view:
            assert not installed
        elif rollback==1:
            assert alloc[-1] in freed and not any(a.read(installed[0],16))
        else:
            assert len(installed)==1 and alloc[-1] not in freed
            media=int.from_bytes(a.read(installed[0]+8,8),'little')
            assert media and a.read(media+5,3)==bytes([int(not rollback),0,1])
            expected=81920+4096+128*262144 if version==2 else (16*262144+512 if view else 81920)
            assert int.from_bytes(a.read(media+24,8),'little')==expected-1
        print('PASS UEFI CreateDisk seal/view/rollback',version,view,rollback)
