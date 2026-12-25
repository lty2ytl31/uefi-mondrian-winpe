#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise linked ARM64 LU4 reader and GPIO guard. No device or storage writes."""
import json, runpy, struct, sys, uuid, zlib
from pathlib import Path
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X30, UC_ARM64_REG_PC
if not __debug__:
    raise RuntimeError('assertions required')
out = Path(sys.argv[1])
ref = out/'native-boot-manager/usb-reference'
synthetic='--synthetic' in sys.argv
if synthetic:
    import io
    blob=bytearray(48*4096)
    mdt=bytearray(116)
    struct.pack_into('<H',mdt,44,2)
    struct.pack_into('<8I',mdt,84,1,0,0,0,128,128,0,0)
    struct.pack_into('<HBHBH',blob,11,4096,4,1,2,512)
    struct.pack_into('<H',blob,22,12)
    struct.pack_into('<I',blob,32,97280)
    blob[510:512]=bytes([85,170])
    for fat in (1,13): blob[fat*4096:fat*4096+10]=bytes([255])*10
    def directory(where,name,attr,c,n):
        struct.pack_into('<11sB14xHI',blob,where,name,attr,c,n)
    directory(25*4096,b'IMAGE      ',16,2,0)
    directory(29*4096,b'ADSP    MDT',32,3,len(mdt))
    directory(29*4096+32,b'ADSP    B01',32,4,128)
    blob[33*4096:33*4096+len(mdt)]=mdt
    disk=io.BytesIO(blob)
    g={'table-length':128,'id':str(uuid.UUID(int=50)),'partitions':[
        dict(type=str(uuid.UUID(int=10+i//2)),uuid=str(uuid.UUID(int=20+i)),
             name=name,start=start,size=49152 if i<2 else 97280)
        for i,(name,start) in enumerate(zip(['boot_a','boot_b','modem_a','modem_b'],
                                             [131334,456747,5126,330539]))]}
    print('SYNTHETIC GPT + FAT16 (not stock firmware)')
else:
    disk = (ref/'stock-modem.img').open('rb')
    g = json.loads((out/'gpt-review/k60-gpt-layout.json').read_text())['drives'][4]['table']
    mdt=(ref/'adsp/adsp.mdt').read_bytes()
emu = runpy.run_path('scripts/test-winpe-ddr16.py')
dll = next(Path('Build/mondrianWin11InstallPkg').rglob('DEBUG/MondrianWinPeUsbDxe.dll'))
a = emu['Arm'](dll)
M, bus, slot, tmp, buf, end = 0x300000,0x301000,0x302000,0x310000,0x500000,emu['END']
a.uc.mem_map(buf, 0x4000000)
def call(name,*args):
    a.uc.reg_write(UC_ARM64_REG_X30,end)
    a.run(a.addr[name],end,*args)
    return a.arg(0)
def q(addr):
    return int.from_bytes(a.read(addr,8),'little')
def ret(v=0):
    a.uc.reg_write(UC_ARM64_REG_X0,v)
    a.uc.reg_write(UC_ARM64_REG_PC,a.uc.reg_read(UC_ARM64_REG_X30))
reads=[]
def scsi(mu,pc,size,data):
    assert a.arg(0)==4
    l,n,target=a.arg(1),a.arg(2),a.arg(3)
    reads.append((l,n))
    if l==1:
        assert n==5
        b=gpt
    elif l==713727:
        b=backup
    elif l==713721:
        b=mirror[:4096*n]
    else:
        assert base<=l and l+n<=base+97280
        disk.seek((l-base)*4096)
        b=disk.read(n*4096)
        if case=='fat2' and l==base+13: b=bytes([b[0]^1])+b[1:]
        if case=='bad-bpb' and l==base:
            b=b[:13]+bytes(1)+b[14:]
    assert len(b)==4096*n
    a.write(target,b)
    ret()
a.uc.hook_add(uc.UC_HOOK_CODE,scsi,begin=end+64,end=end+64)
a.ptr(bus,end+64)
def hook(name,fun):
    pc=a.addr[name]
    a.uc.hook_add(uc.UC_HOOK_CODE,lambda *_:fun(),begin=pc,end=pc)
def copy():
    a.write(a.arg(0),a.read(a.arg(1),a.arg(2)))
    ret(a.arg(0))
hook('CopyMem',copy)
for case in ['bad-header','bad-array','backup','mirror','duplicate','type','dual','none','bad-bpb','a','b']+(['fat2'] if synthetic else []):
    base=5126 if case=='a' else 330539
    arr=bytearray(int(g['table-length'])*128)
    for i,e in enumerate(g['partitions']):
        active=e['name'] in ('boot_a','boot_b') and (case=='dual' or
            (case!='none' and e['name']=='boot_'+('a' if case=='a' else 'b')))
        struct.pack_into('<16s16sQQQ72s',arr,i*128,uuid.UUID(e['type']).bytes_le,
                         uuid.UUID(e['uuid']).bytes_le,e['start'],e['start']+e['size']-1,
                         int(active)<<50,e['name'].encode('utf-16-le'))
    if case=='duplicate': arr[-128:]=arr[:128]
    if case=='type':
        boot=next(i for i,e in enumerate(g['partitions']) if e['name']=='boot_b')
        modem=next(i for i,e in enumerate(g['partitions']) if e['name']=='modem_b')
        arr[modem*128:modem*128+16]=arr[boot*128:boot*128+16]
    h=bytearray(struct.pack('<8sIIIIQQQQ16sQIII',b'EFI PART',65536,92,0,0,1,
        713727,6,713720,uuid.UUID(g['id']).bytes_le,2,len(arr)//128,128,zlib.crc32(arr)))
    struct.pack_into('<I',h,16,zlib.crc32(h))
    backup=bytearray(h)
    struct.pack_into('<I',backup,16,0)
    struct.pack_into('<QQ',backup,24,713727,1)
    struct.pack_into('<Q',backup,72,713721)
    struct.pack_into('<I',backup,16,zlib.crc32(backup))
    if case=='backup': backup[16]^=1
    backup=bytes(backup).ljust(4096,bytes(1))
    mirror=bytes(arr).ljust(16384,bytes(1))
    if case=='mirror': mirror=bytes([mirror[0]^1])+mirror[1:]
    if case=='bad-header': h[8]^=1
    if case=='bad-array': arr[0]^=1
    gpt=bytes(h).ljust(4096,b'\0')+bytes(arr).ljust(16384,b'\0')
    a.write(M,struct.pack('<QQQQQQ',bus,0,tmp,tmp+20480,0,0))
    reads.clear()
    status=call('MountModem',M,slot)
    print(case,hex(status),len(reads))
    if case not in ('a','b'):
        assert status and len(reads)<=6
        continue
    assert not status and q(slot)==int(case=='b')
    a.ptr(slot+8,buf)
    assert not call('PrivateFile',M,0,len(mdt),len(mdt),slot+8,0)
    assert a.read(buf,len(mdt))==mdt
    count=total=0
    for i in range(1,int.from_bytes(mdt[44:46],'little')):
        typ,_,_,_,size,_,flags,_=struct.unpack_from('<8I',mdt,52+i*32)
        if typ!=1 or not size or flags>>24&7==2: continue
        assert size<0x4000000 and not call('PrivateFile',M,i,size,size,slot+8,0),i
        count+=1
        total+=size
    assert count and call('PrivateFile',M,100,0,1,slot+8,0)
    before=len(reads)
    for l,n in [(1,5),(base-1,4),(base+97279,4)]:
        assert call('ReadLu4',M,l,n,buf), (l,n,a.arg(0))
    assert len(reads)==before
    print('PASS', 'synthetic' if synthetic else 'stock', 'MDT byte match, segments',count,'bytes',total,'READ10',before)
core,owner,obs,chan=0xc400000,0xc42d014,0xc4400a0,0xc505000
a.uc.mem_map(core,0x110000)
def reg(addr,val):
    a.write(addr,struct.pack('<I',val))
reg(core,0x70000000)
reg(core+4,6)
reg(core+0x2014,0x28e00)
reg(obs+8,1)
reg(chan+8,1)
def mmio(mu,kind,addr,width,val,data):
    assert width==4
    if addr==obs:
        reg(obs+24,regs[val>>4&255])
    elif addr==chan:
        assert val==0x440 and case!='foreign'
        writes.append(q(chan+16)&255)
        if case!='stuck':regs[68]=writes[-1]
    else:
        assert addr==chan+16 and case!='foreign'
a.uc.hook_add(uc.UC_HOOK_MEM_WRITE,mmio,begin=core,end=core+0x10ffff)
hook('MicroSecondDelay',ret)
for case in ['foreign','analog','input','disabled','mux','output','bidir','stuck']:
    regs={4:16,5:17,64:{'analog':3,'input':0,'output':1}.get(case,2),
          68:1 if case=='mux' else 0,70:0 if case=='disabled' else 128}
    reg(owner,int(case=="foreign"))
    writes=[]
    s=call('ResetUsb2Repeater')
    assert writes==([0,128] if case in ('output','bidir','stuck') else [])
    assert (not s)==(case in ('output','bidir'))
    assert bool(a.read(a.addr['mResetPending'],1)[0])==(case=='stuck')
    print('PASS GPIO',case,writes,hex(s))
