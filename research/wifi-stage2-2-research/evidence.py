"""Small offline checks only. Does not rerun existing emulations or use a device."""
from driver import *
L=Path('logs')
read=lambda n:(L/n).read_text()
for k in ('base','qc-base','plain','qc','qc-type1','qc-bad'):
 s=read(k+'.log')
 assert 'PASS 16/16' in s and 'interface 1 controllers []' in s and 'post-store snapshots 0' in s
 assert len(read(k+'.tsv').splitlines())==1
 print(next(x for x in s.splitlines() if x.startswith('DISCOVERY')))
assert len(read('irq.log').splitlines())==19 and len(read('dma.log').splitlines())==13
assert read('policy-cases.log').endswith('PASS 24\n')
for n in [8,16]:
 assert re.search('MSI '+str(n)+r' +D0 00000000 create calls +'+str(n)+' ',read('irq.log'))
for n in (0,1):
 for tag,ptr in [('normal','0x41000000'),('physical','0x85000000')]:
  assert ptr in next(x for x in read('dma.log').splitlines() if x.startswith(f'{n} {tag} '))
assert len([s for s in read('driver.log').splitlines() if s.startswith('import ')])==140
inf=(q/'qcwlan8280.inf').read_text('utf-16')
for n,x in enumerate(inf.splitlines(),1):
 if re.search('DmaRemappingCompatible|RemappingSupported|RemappingFlags|MessageNumberLimit|MSISupported|SUBSYS_010817CB|DriverVer',x,re.I):print(n,x)
print('metadata: rva name config-offset length apparent-default min max')
for idx in [0x2bd418,0x2bdf68,0x2be628,0x2bedc0,0x2bf630,0x2bfb40,0x2bfee8]:
 addr,kind,off,size,default,mn,mx=struct.unpack_from('<QIIQQQQ',buf,idx)
 print(hex(idx),buf[addr-B:addr-B+112].decode('utf-16le','ignore').split(chr(0))[0],hex(off),size,default,mn,mx)
for x in [0x8534,0x8568,0x8694,0x87d0,0x90880,0x10e0d4,0x1729e8]:
 print('candidate',dis(x,x+4).splitlines()[-1].strip())
gic=Path(os.environ['rev'])/'gic600.txt'
g=gic.read_text().split('4.3            Distributor registers (GICA) for message-based SPIs summary')[-1][:3200]
for off,n in ((64,'SETSPI_NSR'),(72,'CLRSPI_NSR'),(80,'SETSPI_SR'),(88,'CLRSPI_SR')):
 assert re.search('0x%04X'%off+r'\s+GICA_'+n,g),n
 print('alias',hex(0x17110000+off),n)
page=0x17110000
assert len({(page+x)>>12 for x in range(4096)})==1
assert all((page+x)>>12 not in (0x17100,0x17150,0x17180) for x in range(4096))
print('4KiB same leaf: 1024 DWORDs, 2 NS WO, 2 optional Secure WO, 1020 reserved. No data mask in PTE.')
print('potential INTIDs in legacy SPI number space 32..1019 outside 800..815 =',len(set(range(32,1020))-set(range(800,816))),'before hardware security/implementation checks')
path=Path(os.environ['repo'])/'Platforms/Xiaomi/mondrianPkg/Drivers/MondrianWifiDxe'
for h in ('Wifi.c','Identity.h','Phase2.h'):
 s=(path/h).read_text()
 for i,x in enumerate(s.splitlines(),1):
  if re.search(r'WIFI_ITS|PARF\+0x2c00|Hash \?|DBI\+4,|Va = I ',x):print(h,i,x.strip())
assert '0x17150000U' in (path/'Identity.h').read_text()
assert '0x17110000' not in (path/'Identity.h').read_text()
print('PASS existing evidence and address arithmetic only')
