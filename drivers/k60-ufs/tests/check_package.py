#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate the signed Storport INF, CAT, binary and actual target exports."""
import configparser, sys, pefile
from asn1crypto import cms,core
from hashlib import sha256
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from catalog import p
if not __debug__: raise RuntimeError("enable assertions")
pkg,wim,cer=map(Path,sys.argv[1:])
data=(pkg/'K60Ufs.inf').read_bytes()
assert data.decode('utf-16').replace('\r\n','\n')==(Path(__file__).resolve().parents[1]/'K60Ufs.inf').read_text()
c=configparser.ConfigParser(interpolation=None,allow_no_value=True)
c.read_string(data.decode('utf-16'))
assert c['Version']['Class']=='SCSIAdapter' and c['Version']['CatalogFile']=='K60Ufs.cat'
assert c['Version']['DriverVer'].endswith(',0.3.0.0')
assert c['K60.NTarm64.10.0...22000']['%Device%']==r'Install,ACPI\K60U0001'
assert c['Install.NT.Services']['AddService']=='K60Ufs,0x00000002,DriverService'
assert c['Install.NT']['CopyFiles']=='DriverCopy' and c['DestinationDirs']['DriverCopy']=='12'
assert list(c['DriverCopy'])==list(c['SourceDisksFiles'])==['k60ufs.sys']
s=c['DriverService']
assert (s['ServiceType'],s['StartType'],s['ServiceBinary'],s['LoadOrderGroup'])==('1','0',r'%12%\K60Ufs.sys','"SCSI Miniport"')
blob=(pkg/'K60Ufs.sys').read_bytes()
img=pefile.PE(data=blob)
assert img.FILE_HEADER.Machine==0xaa64 and img.OPTIONAL_HEADER.Subsystem==1
assert img.OPTIONAL_HEADER.CheckSum==img.generate_checksum()!=0 and not img.OPTIONAL_HEADER.DllCharacteristics&0x8000
cat=cms.ContentInfo.load((pkg/'K60Ufs.cat').read_bytes(),strict=True)['content']
assert len(cat['certificates'])==1 and cat['certificates'][0].dump()==cer.read_bytes()==(pkg/'K60Test.cer').read_bytes()
ctl=cat['encap_content_info']['content'].parsed
entries={x.dump() for x in core.SequenceOf.load(ctl[4].dump(),spec=core.Sequence)}
assert entries=={p.member('K60Ufs.inf',sha256(data).digest()),p.member('K60Ufs.sys',p.authenticode(blob))}
print('PASS INF, ARM64 PE checksum, service, SYS/INF catalog members and certificate')
assert len(img.DIRECTORY_ENTRY_IMPORT)==1
imp=img.DIRECTORY_ENTRY_IMPORT[0]
assert imp.dll.lower()==b'storport.sys'
target=pefile.PE(str(wim/'storport.sys'))
assert target.FILE_HEADER.Machine==0xaa64
symbols={s.name for s in target.DIRECTORY_ENTRY_EXPORT.symbols}
assert all(x.name and x.name in symbols for x in imp.imports)
print('PASS',len(imp.imports),'WIM storport.sys imports')
