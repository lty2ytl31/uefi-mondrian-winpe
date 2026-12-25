#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate the ARM64 installer profile after test-winpe-ddr16.py --win11-install."""
import re, runpy, struct, subprocess, sys
from pathlib import Path

if not __debug__:
    raise RuntimeError("Enable assertions")
scripts = Path(__file__).parent
hw = runpy.run_path(str(scripts/'verify-winpe-hw.py'))
emu = runpy.run_path(str(scripts/'test-winpe-ddr16.py'))
out = Path(sys.argv[1]).resolve()
root = Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
dst = out/'acpi'
dst.mkdir(exist_ok=True)
fd, fv = hw['payload'](out/'K60-Win11-USB-Install-boot_b.img')
tables = {k.decode():v for k,v in hw['read_tables'](fv,True).items()}
assert set(tables)=={'FACP','APIC','GTDT','PPTT','DSDT','K60TS001','K60UFS01'}
usb=(root/'mondrian/Win11UsbAcpi/OUTPUT/Win11Usb.aml').read_bytes()
assert fv.count(usb)==1 and usb[:4]==b'SSDT'
tables['USB0']=usb
tables['SRAT']=(out/'checks/mondrian.srat').read_bytes()
assert not any(token in fv for token in (b'KPNL',b'KFRM',b'K60P1440',b'K60G0730'))
for token in (b'GPU0',b'PNL0',b'PNP0A08',b'PNP0A03',b'QCOM24A5'):
    assert not any(token in v for v in tables.values())
for name,v in tables.items():
    assert len(v)==int.from_bytes(v[4:8],'little')
    if name in ('APIC','PPTT'):
        assert v[9]==0
        v=v[:9]+bytes([-sum(v)%256])+v[10:] # AcpiPlatformDxe installation
    assert sum(v)%256==0,name
    (dst/(name+'.aml')).write_bytes(v)
    print(name,len(v),'rev',v[8],'checksum OK',hex(v[9]))
f=tables['FACP']
assert len(f)==276 and f[8]==6 and f[45]==8 and f[129:132]==bytes([1,0,5])
assert int.from_bytes(f[112:116],'little')==1<<20 and not any(f[116:129])
a=tables['APIC']
assert struct.unpack_from('<Q',a,692)==(0x17100000,) and a[704]==3
assert all(struct.unpack_from('<I',a,44+80*i+20)==(23,) for i in range(8))
g=tables['GTDT']
assert len(g)==156 and g[8]==2
assert struct.unpack_from('<8I',g,48)==(29,4,30,4,27,4,26,4)
assert struct.unpack_from('<II',g,88)==(1,96)
assert struct.unpack_from('<QII',g,100)==(0x17420000,1,20)
assert struct.unpack_from('<QQ5I',g,120)==(0x17421000,0x17422000,40,0,38,0,2)
# Decode actual _CRS values, including simultaneous use by all three devices.
nodes={'USB0':('K60X0001',[(0xa600000,0x8000)],165),
       'UFS0':('K60U0001',[(0x1d84000,0x15000)],297),
       'TSC0':('K60T9916',[(0xf110000,0x6000),(0xf147000,0x1000),(0x17a20000,0x2000)],None)}
cmd=';'.join(fr'evaluate \_SB.{n}.{k}' for n in nodes for k in
    (['_HID','_UID','_STA','_CCA','_CRS']+(['_CID'] if n=='USB0' else [])))
log=subprocess.check_output(['acpiexec','-b',cmd,'DSDT.aml','USB0.aml','K60UFS01.aml','K60TS001.aml'],cwd=dst,text=True,stderr=subprocess.STDOUT)
(out/'checks/acpiexec.log').write_text(log)
assert 'failed' not in log.lower() and 'ACPI Error' not in log
assert [int(n,16) for n in re.findall(r'\[Integer\] = ([0-9A-F]+)',log)]==[0,15,0,0,15,0,0,15,0]
assert '= "PNP0D10"' in log
buffers=log.split('[Buffer] Length ')[1:]
assert len(buffers)==3
regions=[(0x17100000,0x10000),(0x17140000,0x20000),(0x17180000,0x200000),(0x17420000,0x3000)]
irqs={23,25,26,27,29,30,38,40}
for (name,(hid,mmio,irq)),buf in zip(nodes.items(),buffers):
    assert log.count('= "'+hid+'"')==1
    actual=bytes.fromhex(''.join(re.findall(r'^\s*[0-9A-F]{4}: ([0-9A-F ]+)',buf,re.M)))
    expected=b''.join(struct.pack('<BHBII',134,9,1,x,y) for x,y in mmio)
    if irq:
        assert irq not in irqs
        irqs.add(irq)
        expected+=struct.pack('<BHBBI',137,6,9 if name=='USB0' else 1,1,irq)
    assert actual==expected+b'\x79\0',(name,actual.hex())
    regions.extend(mmio)
    print(name,hid,'resources match',irq)
s=tables['SRAT']
regions.extend(struct.unpack_from('<QQ',s,i+8) for i in range(204,len(s),40))
regions.sort()
assert all(x+n<=y for (x,n),(y,_) in zip(regions,regions[1:]))
print('PASS no MMIO/DDR overlaps or conflicting IRQs')
# Execute the linked ARM64 menu sorting function. Option description is at +16.
menu=root/'MdeModulePkg/Application/BootManagerMenuApp/BootManagerMenuApp/DEBUG/BootManagerMenuApp.dll'
for labels,want in [
    (['BYDJ PE','Rescan USB storage','Reboot to Fastboot','USB boot: A','USB boot: B'],[0,1,3,4,2]),
    (['BYDJ PE','Reboot to Fastboot'],[0,1]),
    (['Rescan USB storage','USB boot: A','Restart'],[0,1,2]),([],[])]:
    arm=emu['Arm'](menu)
    buf=emu['BUF']
    for i,label in enumerate(labels):
        addr=buf+1024+i*128
        arm.ptr(buf+i*88,i)
        arm.ptr(buf+i*88+16,addr)
        arm.write(addr,(label+'\0').encode('utf-16le'))
    arm.run(arm.addr['PlaceK60UsbOptionsAfterRescan'],emu['END'],buf,len(labels))
    assert [int.from_bytes(arm.read(buf+i*88,8),'little') for i in range(len(labels))]==want
print('PASS linked ARM64 BootManagerMenu USB ordering x4')
for label in ('BYDJ PE','Reboot to Fastboot','Rescan USB storage','USB boot:'):
    assert label.encode('utf-16le') in fv,label
print('PASS menu strings, no GPU or panel device')

# Exercise real ARM64 FADT relocation in both orders. Simulate only allocator,
# protocol storage and the root buffers; never put model addresses into the FD.
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X30, UC_ARM64_REG_PC
def install(high):
    a=emu['Arm'](root/'MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe/DEBUG/AcpiTableDxe.dll')
    pool=0x880000000 if high else 0xc9000000
    a.uc.mem_map(pool,0x40000)
    bs,inst,src,handle=0x310000,0x320000,0x330000,0x331000
    a.ptr(a.addr['gBS'],bs)
    a.ptr(bs+64,0x3ff080)
    a.ptr(bs+40,0x3ff084)
    for i in range(1,6):
        dest=inst+i*4096
        a.ptr(inst+8*i,dest)
        a.write(dest,struct.pack('<4sI',b'XSDT' if i==5 else b'RSDT',44 if i==5 else 40))
    a.write(inst+8192,struct.pack('<8s7xB4xIQ',b'RSD PTR ',2,36,inst+20480))
    for off in (96,104):a.ptr(inst+off,inst+96)
    for off in (112,120,128):a.ptr(inst+off,1)
    allocated=[]
    def alloc(mu,pc,size,user):
        ptr=pool+4096*len(allocated)
        allocated.append(ptr)
        a.ptr(a.arg(2 if pc==0x3ff080 else 3),ptr)
        mu.reg_write(UC_ARM64_REG_X0,0)
        mu.reg_write(UC_ARM64_REG_PC,mu.reg_read(UC_ARM64_REG_X30))
    a.uc.hook_add(uc.UC_HOOK_CODE,alloc,begin=0x3ff080,end=0x3ff084)
    for key in (['DSDT','FACP'] if high else ['FACP','DSDT'])+[k for k in tables if k not in ('DSDT','FACP')]:
        a.write(src,tables[key])
        a.uc.reg_write(UC_ARM64_REG_X30,emu['END'])
        # This linked build specializes version=0x20 and IsFromHob=false (handle in X3).
        a.run(a.addr['AddTableToList'],emu['END'],inst,src,1,handle)
        assert a.arg(0)==0,(key,a.arg(0))
        body=a.read(allocated[-1],len(tables[key]))
        assert body[:4]==tables[key][:4] and not sum(body)%256,key
    fp,dp=[int.from_bytes(a.read(inst+i,8),'little') for i in (56,88)]
    installed=a.read(fp,276)
    assert a.read(dp,len(tables['DSDT']))==tables['DSDT']
    assert struct.unpack_from('<Q',installed,140)==(dp,) and not sum(installed)%256
    assert struct.unpack_from('<I',installed,40)==(0 if high else dp,)
    assert a.read(inst+20480+4,4)==struct.pack('<I',36+8*(len(tables)-1))
    assert not sum(a.read(inst+20480,36+8*(len(tables)-1)))%256
    print('PASS AcpiTableDxe AddTableToList X_DSDT',hex(dp),'checksum',hex(installed[9]))
    return installed
install(False)
(dst/'FACP-installed.aml').write_bytes(install(True))
