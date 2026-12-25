"""Offline ARM64 resource-list replay only. No kernel, hardware or device access."""
from pathlib import Path
from struct import pack, unpack_from
from hashlib import sha256
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import *
import os
driver=Path(os.environ["q"])/"qcwlan8280.sys"
assert sha256(driver.read_bytes()).hexdigest()=='aa48b6d60275c041711f06ad59ab921eb605e6d004fc1d079f9613c396458cbe'
pe=pefile.PE(str(driver))
base=pe.OPTIONAL_HEADER.ImageBase
image=pe.get_memory_mapped_image()
assert image[0x3ad038:].startswith(b'WlanBusNICMapHWResources\0')
a=0x30b9c0
while a>0:
    n,cnt,num=unpack_from('<QII',image,a)
    parts=[]
    for i in range(num):
        k,x,y=unpack_from('<QHH',image,a+16*i+16)
        parts.append((image[k-base:k-base+24].split(b'\0')[0].decode(),x,y))
    print('driver table count, (role,length,offset)',cnt,parts)
    a=n-base

def test(label,counts,mem=1,fail=False):
    u=Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(base,(len(image)+4095)&~4095)
    u.mem_write(base,image)
    u.mem_map(0x100000,0x100000)
    ctx,adapter,raw,translated,funcs=0x110000,0x120000,0x140000,0x150000,0x160000
    def ptr(a,v):u.mem_write(a,pack('<Q',v))
    ptr(ctx+0x3b0,adapter);ptr(adapter+24,0x130000);ptr(0x130010,0x131000)
    ptr(base+0x3332d8,funcs)
    for loc in (raw,translated):
        desc=[pack('<BBHQII',3,1,0,0x63e00000+i*0x200000,0x200000,0) for i in range(mem)]
        for i,count in enumerate(counts):
            if count is None: # INTx, level 181
                desc.append(pack('<BBHIIQ',2,3,0,181,181,1))
            elif loc==raw:
                desc.append(pack('<BBHHHIQ',2,1,3,0,count,0x320+i,255))
            else:
                desc.append(pack('<BBHHHIQ',2,1,3,9,0,0x900+i,255))
        if desc:u.mem_write(loc,b''.join(desc))
    for i in (0x980,0x988,0x9d8,0x468,0x650):ptr(funcs+i,0x180000+i)
    ptr(base+0x28a488,0x181000)
    rd=u.reg_read; wr=u.reg_write
    wr(UC_ARM64_REG_SP,0x1ff000);wr(UC_ARM64_REG_LR,0x190000)
    wr(UC_ARM64_REG_X0,ctx);wr(UC_ARM64_REG_X1,raw);wr(UC_ARM64_REG_X2,translated)
    creates=[];require=[];notes=[]
    def hook(u,pc,size,_):
        off=pc-base
        def ret(v=None):
            if v is not None:wr(UC_ARM64_REG_X0,v&((1<<64)-1))
            wr(UC_ARM64_REG_PC,rd(UC_ARM64_REG_LR))
        x,y,z=[rd(t) for t in (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2)]
        if pc==0x181000:ret() # indirect call guard stub
        elif pc==0x180980:ret(len(desc))
        elif pc==0x180988:
            assert z<len(desc) and y in (raw,translated)
            ret(y+20*z)
        elif pc==0x180468: # WdfInterruptCreate stub
            creates.append(len(creates));ptr(rd(UC_ARM64_REG_X4),0x1a0000+len(creates)*64);ret(0xc000009a if fail else 0)
        elif pc==0x180650:ret(ctx if y==0x1d0000 else y)
        elif pc==0x1809d8:ret(0)
        elif off==0x009a98:notes.append(rd(UC_ARM64_REG_X3)-base);ret(0)
        elif off==0x124cc8:
            assert y==20 and rd(UC_ARM64_REG_X3)==20
            u.mem_write(x,bytes(u.mem_read(z,20)));ret(0)
        elif off==0x1e49a8:ret(0x1b0000)
        elif off==0x124ba0:
            def string(a):return bytes(u.mem_read(a,32)).split(b'\0')[0]
            ret(0 if string(x)==string(y) else 1)
        elif off==0x03c260:
            assert bytes(u.mem_read(x,16)).decode('utf-16le')=='MSICount'
            require.append(y);ret(0)
    u.hook_add(UC_HOOK_CODE,hook)
    try:u.emu_start(base+0x3abf08,0x190000,count=50000)
    except Exception:
        print('PC',hex(rd(UC_ARM64_REG_PC)));raise
    assert rd(UC_ARM64_REG_PC)==0x190000
    status=rd(UC_ARM64_REG_W0)
    d0='skipped'
    if status==0:
        wr(UC_ARM64_REG_LR,0x190000)
        wr(UC_ARM64_REG_X0,0x1d0000);wr(UC_ARM64_REG_X1,3)
        u.emu_start(base+0x34bb0,0x190000,count=5000)
        assert rd(UC_ARM64_REG_PC)==0x190000
        assert rd(UC_ARM64_REG_W0)==(0xc0000001 if require else 0)
        assert (0x20c748 in notes)==bool(require)
        d0=f"{rd(UC_ARM64_REG_W0):08x}"
    if counts in ([8],[16]) and status==0:
        def flags():return int.from_bytes(u.mem_read(adapter+0x8568,4),'little')
        for off,bit in ((0x34ed0,256),(0x34bb0,0))*2:
            wr(UC_ARM64_REG_LR,0x190000)
            wr(UC_ARM64_REG_X0,0x1d0000);wr(UC_ARM64_REG_X1,4)
            u.emu_start(base+off,0x190000,count=5000)
            assert rd(UC_ARM64_REG_PC)==0x190000 and rd(UC_ARM64_REG_W0)==0
            print('power',hex(off),hex(flags()))
            assert flags()&256==bit
    print(f'{label:15} D0 {d0:8} create calls {len(creates):2}  MSI request {str(require):3}  status {status:08x}  unexpected={notes.count(0x3ad150)}')
    if mem!=1 or counts in ([12],[32]) or fail:assert status>>31
    elif counts in ([8],[16]):assert status==0 and len(creates)==counts[0] and not require
    else:assert not creates and require==[8]
test('no interrupt',[])
test('INTx',[None])
for n in (1,2,4,7,8,12,16,32):test('MSI '+str(n),[n])
for n in (8,16):test('MSI-X '+str(n),[1]*n)
test('WDF failure',[8],fail=True)
test('no MEM',[8],mem=0)
test('two MEM',[8],mem=2)
