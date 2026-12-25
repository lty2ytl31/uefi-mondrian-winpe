"""Inspect the installed interface ABI, not live hardware."""
from trace import *
from pathlib import Path
import unicorn as u,struct
from unicorn.arm64_const import UC_ARM64_REG_X0 as X,UC_ARM64_REG_SP as SP,UC_ARM64_REG_LR as LR,UC_ARM64_REG_PC as PC
assert hashlib.sha256(p.__data__).hexdigest()=='db0c8b367c1927eb4d39d922cb54da4621e9b3c241e2655d33c5ecd46719aa13'
p.parse_data_directories(directories=[0])
exports={s.name.decode() for s in p.DIRECTORY_ENTRY_EXPORT.symbols if s.name}
print('nt exports containing iommu/smmu:',sorted(s for s in exports if re.search('iommu|smmu',s,re.I)))
assert {'IoGetIommuInterface','IoGetIommuInterfaceEx'}<=exports
assert not {'ExtEnvRegisterIommu','ExtDiscoverSmmu','HalpIommuRegisterBuiltinPlugins','SmmupProcessIortTable'}&exports
m=u.Uc(u.UC_ARCH_ARM64,u.UC_MODE_ARM)
m.mem_map(B,p.OPTIONAL_HEADER.SizeOfImage);m.mem_write(B,p.get_memory_mapped_image())
m.mem_map(0x100000,0x100000)
out=0x120000
for v,res,ptr in [(i,0,out) for i in range(5)]+[(3,1,out),(3,0,0)]:
 m.mem_write(out,bytes(256))
 for i,k in enumerate((v,res,ptr)):m.reg_write(X+i,k)
 m.reg_write(SP,0x1fe000);m.reg_write(LR,0x100000)
 m.emu_start(sym['HalpGetIommuInterfaceEx'],0x100000,count=1000)
 assert m.reg_read(PC)==0x100000
 status=m.reg_read(X);data=m.mem_read(out,256)
 n,version=struct.unpack_from('<QI',data)
 print('HalpGetIommuInterfaceEx',v,res,bool(ptr),hex(status),n)
 if v not in [1,2,3] or res or not ptr:
  assert status&0x80000000 and not any(data);continue
 assert not status and version==v and n==[0,120,192,232][v] and not any(data[n:])
 for off in range(16,n,8):
  x=struct.unpack_from('<Q',data,off)[0]
  print(hex(off),hex(x-B),','.join(k for k,j in sym.items() if j==x and 'iommu' in k.lower()) or rev.get(x,'?'))
km=Path(os.environ['km'])
for name in ('nthalext.h','wdm.h'):
 s=(km/name).read_text(errors='ignore')
 print(name,'iommu occurrences',len(re.findall('iommu',s,re.I)))
 if name=='wdm.h':
  for i in (1,2,3):
   subs=s.split('typedef struct _DMA_IOMMU_INTERFACE_V%d {'%i)[1].split('}')[0]
   print('WDK v',i, re.findall('PIOMMU_[A-Z0-9_]+',subs))
for f in [*Path(os.environ['b']+'/refs/unpack').glob('qc*mmu*/*.sys'),*Path(os.environ['pe']).glob('*.sys')]:
 pkg=pefile.PE(str(f))
 print(f.name,hashlib.sha256(f.read_bytes()).hexdigest(),[i.name.decode() for d in pkg.DIRECTORY_ENTRY_IMPORT for i in d.imports if i.name and re.search(b'iommu|smmu|dmaadapter|dmaremap|scattergather',i.name,re.I)])
