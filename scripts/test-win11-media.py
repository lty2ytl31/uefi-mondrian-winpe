# SPDX-License-Identifier: BSD-2-Clause-Patent
"""BYDJ instruction replay and installed USB BlockIo retirement ABI."""
import runpy, sys, struct, hashlib, uuid
from pathlib import Path
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X21, UC_ARM64_REG_X22, UC_ARM64_REG_X23, UC_ARM64_REG_PC, UC_ARM64_REG_X30
import pefile
if not __debug__: raise RuntimeError('Enable assertions')
emu = runpy.run_path('scripts/test-winpe-ddr16.py')
root = Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
exe = Path(sys.argv[1])
assert hashlib.sha256(exe.read_bytes()).hexdigest() == 'a6a54c95f5d1c393553737ffeb00bd83e30f4b5b727111a047b878e7d4ef95f1'
pe = pefile.PE(str(exe))
code = pe.get_data(0x5cd18,36)
assert pe.OPTIONAL_HEADER.SizeOfImage == 0x2c6000
assert struct.unpack_from('<III',code,8) == (0xaa1603e2,0xaa1703e0,0xb9400d28)
io, media, pc = 0xdd74f630, 0xdd74f680, 0xdcd14d18
for size in (0,512,4096):
    m = uc.Uc(uc.UC_ARCH_ARM64,uc.UC_MODE_ARM)
    for x in (io,pc): m.mem_map(x & ~4095,4096)
    m.mem_write(pc,code)
    m.mem_write(io+8,struct.pack('<Q',media if size else 0))
    m.mem_write(media+12,struct.pack('<I',size))
    for r,v in [(UC_ARM64_REG_X21,1),(UC_ARM64_REG_X22,0xd07),(UC_ARM64_REG_X23,io)]: m.reg_write(r,v)
    bad=[]
    m.hook_add(uc.UC_HOOK_CODE,lambda *args:None)
    m.hook_add(uc.UC_HOOK_MEM_READ_UNMAPPED,lambda m,t,a,*_:bad.append(a))
    try: m.emu_start(pc,pc+36)
    except uc.UcError:
        print(size,bad,hex(m.reg_read(UC_ARM64_REG_PC)))
        assert not size and bad==[12] and m.reg_read(UC_ARM64_REG_PC)==pc+16
    else:
        assert size and m.reg_read(UC_ARM64_REG_X21-18)==size
    print('PASS Microsoft ReadBlocks setup',size,'FAR',bad)
for module in ['PartitionDxe','UsbMassStorageDxe']:
    dll=next(root.rglob('DEBUG/'+module+'.dll'))
    a=emu['Arm'](dll)
    a.write(emu['BASE'],pefile.PE(str(dll)).get_memory_mapped_image(ImageBase=emu['BASE']))
    st,table,snap,io,media=range(0x310000,0x315000,4096)
    a.ptr(a.addr['gST'],st)
    a.ptr(st+104,1)
    a.ptr(st+112,table)
    a.write(table,uuid.UUID('85d388ef-c958-4db2-8958-18cc45de7207').bytes_le+struct.pack('<Q',snap))
    a.ptr(io+8,media)
    a.write(media+5,b'\1')
    a.write(media+12,struct.pack('<I',512))
    a.write(st,b'IBI SYST')
    bs=0x316000
    a.ptr(st+96,bs)
    a.ptr(a.addr['gBS'],bs)
    holds=[]
    def service(mu,addr,size,data):
        from unicorn.arm64_const import UC_ARM64_REG_X0
        if addr==bs+0x440:
            assert a.arg(3)==io-32
            holds.append(a.arg(3))
        mu.reg_write(UC_ARM64_REG_X0,0)
        mu.reg_write(UC_ARM64_REG_PC,mu.reg_read(UC_ARM64_REG_X30))
    for off,entry in [(24,0x400),(32,0x420),(368,0x440)]:
        a.ptr(bs+off,bs+entry)
        a.uc.hook_add(uc.UC_HOOK_CODE,service,begin=bs+entry,end=bs+entry)
    def retire(usb):
        a.uc.reg_write(UC_ARM64_REG_X30,emu['END'])
        a.run(a.addr['K60Retire'],emu['END'],io,io-32,usb)
        return a.arg(0)
    for magic,n,count in [(b'BAD!',1552,1),(b'K6B2',1551,0),(b'K6B2',1552,65)]:
        a.write(snap,struct.pack('<4sIQ',magic,n,count))
        assert not retire(1) and not holds
    a.write(snap,struct.pack('<4sIQ',b'K6B2',1552,0))
    if module=='PartitionDxe': assert not retire(0) and not holds
    assert retire(1) and retire(1) and holds==[io-32]
    assert a.read(snap+8,8)==struct.pack('<Q',1) and a.read(snap+39,1)==bytes([1])
    assert a.read(media+5,3)==b'\0\0\1' and a.read(media+12,4)==struct.pack('<I',512)
    assert a.read(io+8,8)==struct.pack('<Q',media)
    for callback in struct.unpack('<4Q',a.read(io+16,32)):
        a.uc.reg_write(UC_ARM64_REG_X30,emu['END'])
        a.run(callback,emu['END'],io)
        assert a.arg(0)==0x800000000000000c
    print('PASS linked USB retirement, non-USB exclusion, idempotent retirement, four EFI_NO_MEDIA callbacks')
menu=next(root.rglob('DEBUG/BootManagerMenuApp.dll'))
a=emu['Arm'](menu)
a.write(emu['BASE'],pefile.PE(str(menu)).get_memory_mapped_image(ImageBase=emu['BASE']))
def path_hook(mu,addr,size,unused):
    from unicorn.arm64_const import UC_ARM64_REG_X0
    mu.reg_write(UC_ARM64_REG_X0,0x310000)
    mu.reg_write(UC_ARM64_REG_PC,mu.reg_read(UC_ARM64_REG_X30))
addr=a.addr['DevicePathFromHandle']
a.uc.hook_add(uc.UC_HOOK_CODE,path_hook,begin=addr,end=addr)
for node,expected in [(5,1),(0x19,0)]:
    a.write(0x310000,bytes([1,4,20,0])+bytes(16)+bytes([3,node,6,0,1,0,127,255,4,0]))
    a.uc.reg_write(UC_ARM64_REG_X30,emu['END'])
    a.run(a.addr['K60UsbPath'],emu['END'],1)
    assert a.arg(0)==expected
print('PASS linked BootManagerMenuApp USB / UFS device path gate')

# Exercise real USBMassDriverBindingStop across separate Stop requests.  Mock
# only UEFI protocol services and the BOT transport, never the reference count.
dll=next(root.rglob('DEBUG/UsbMassStorageDxe.dll'))
a=emu['Arm'](dll)
a.write(emu['BASE'],pefile.PE(str(dll)).get_memory_mapped_image(ImageBase=emu['BASE']))
bs,owner,transport,driver,handles=range(0x310000,0x315000,4096)
parent=0x321000
a.ptr(a.addr['gBS'],bs)
a.ptr(a.addr['gST'],0)
a.write(owner,struct.pack('<4Q',parent,2,0x321234,transport))
a.ptr(transport+40,bs+0x800)
released=[]
cleanup=[]
def stub(mu,pc,size,unused):
    from unicorn.arm64_const import UC_ARM64_REG_X0
    result=0
    if pc==bs+0x800:
        cleanup.append(a.arg(0))
    elif pc==a.addr['FreePool'] or pc==bs+0x400+72:
        assert a.arg(0) not in released
        released.append(a.arg(0))
    elif pc==bs+0x400+280:
        if a.arg(0)!=parent: a.ptr(a.arg(2),a.arg(0)+48)
    elif pc==bs+0x400+336 and refuse:
        result=0x800000000000000f
    mu.reg_write(UC_ARM64_REG_X0,result)
    mu.reg_write(UC_ARM64_REG_PC,mu.reg_read(UC_ARM64_REG_X30))
for off in (24,32,72,280,288,336):
    a.ptr(bs+off,bs+0x400+off)
for pc in [bs+0x400+i for i in (24,32,72,280,288,336)]+[bs+0x800,a.addr['FreePool'],a.addr['DebugPrint']]:
    a.uc.hook_add(uc.UC_HOOK_CODE,stub,begin=pc,end=pc)
for dev in (0x320000,0x322000):
    a.ptr(dev,owner)
    a.write(dev+20,b'UsbM')
    a.ptr(dev+24,dev)
    a.ptr(dev+40,dev+0x500)
    a.ptr(dev+56,dev+0x100)
    a.ptr(handles,dev)
    for busy,refuse in [(1,False),(0,True),(0,False)]:
        a.ptr(dev+8,busy)
        a.uc.reg_write(UC_ARM64_REG_X30,emu['END'])
        a.run(a.addr['USBMassDriverBindingStop'],emu['END'],driver,parent,1,handles)
        assert bool(a.arg(0))==bool(busy or refuse)
        if busy or refuse:
            assert not cleanup and dev not in released and dev+0x500 not in released
    assert dev in released and dev+0x500 in released
    if dev==0x320000: assert not cleanup and owner not in released
assert cleanup==[0x321234] and released.count(owner)==1
print('PASS ARM64 multi-LUN separate stops, busy and uninstall failures, two paths and one BOT cleanup')
