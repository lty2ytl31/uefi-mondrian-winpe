from pathlib import Path
import runpy,pefile,os,hashlib
for dst in ['inventory']:
 base=Path(os.environ['v'])/dst
 _,fv=runpy.run_path('scripts/verify-winpe-hw.py')['payload'](base/os.environ['img'])
 assert b'IORT' not in fv and b'CSRT' not in fv
 madt=(base/'acpi/APIC.aml').read_bytes()
 assert fv.count(madt[:9]+bytes(1)+madt[10:])==1
 controls={k:runpy.run_path('scripts/verify-winpe-hw.py')['payload'](base.parent/k/os.environ['img'])[1] for k in ('hold','msi16')}
 for name in ['MondrianUfsDxe','UfsPassThruDxe','BdsDxe','ArmCpuDxe','MondrianWifiDxe','DxeCore','BootManagerMenuApp']:
  f=next((Path.cwd()/os.environ['z']/'AARCH64').rglob('DEBUG/'+name+'.dll'))
  p=pefile.PE(str(f));code=next(s for s in p.sections if s.Name.startswith(b'.text'))
  data=code.get_data()[:code.Misc_VirtualSize]
  assert len(data)>0 and fv.count(data)==1,(dst,name)
  print('PASS',dst,name,len(data),hashlib.sha256(data).hexdigest())

  if name in ('UfsPassThruDxe','MondrianUfsDxe'):
   for control,other in controls.items():
    assert other.count(data)==1,(control,name)
    print('PASS packed storage code identical',control,name,len(data))
