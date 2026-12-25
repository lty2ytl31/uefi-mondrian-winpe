import subprocess as sp,tempfile,os,hashlib,pefile
from pathlib import Path
with tempfile.NamedTemporaryFile(dir='tmp',suffix='.wim') as w:
 sp.run(['7z','x','-so',os.environ['iso'],'sources/install.wim'],stdout=w,check=True)
 w.seek(0);h=hashlib.file_digest(w,'sha256').hexdigest();print('index3 WIM',h)
 assert h=='de1c9b5b7d1a7c3eaf946f38d99024d8be3f6dad037f01e29fea5daf75fae4c9'
 for f in ['Wdf01000.sys','pci.sys','ntoskrnl.exe','netadaptercx.sys','ndis.sys','hal.dll']:
  name='Windows/System32/'+('drivers/' if f.endswith('sys') else '')+f
  image=sp.check_output(['wimextract',w.name,'3',name,'--to-stdout'])
  if f=='Wdf01000.sys':Path('tmp/'+f).write_bytes(image)
  else:assert image==(Path(os.environ['pe'])/f).read_bytes()
  v=pefile.PE(data=image).VS_FIXEDFILEINFO[0]
  print(f,v.FileVersionLS>>16,v.FileVersionLS&65535,hashlib.sha256(image).hexdigest())
