"""Offline only, real framework + nt + pci code, synthetic PnP bus service boundaries."""
from trace import *
import unicorn as uc
from unicorn.arm64_const import *
from pathlib import Path
W=0x180000000;P=0x1a0000000
pci=pefile.PE(os.environ['pe']+'/pci.sys')
fx=pefile.PE('tmp/Wdf01000.sys')
def iat(obj,n):
 return next(i.address-obj.OPTIONAL_HEADER.ImageBase for d in obj.DIRECTORY_ENTRY_IMPORT for i in d.imports if i.name==n.encode())
assert iat(fx,'IoGetDmaAdapter')==0xba148
images={W:fx.get_memory_mapped_image(),B:p.get_memory_mapped_image(),P:pci.get_memory_mapped_image()}
assert [int.from_bytes(images[W][0xb0058+8*k:0xb0060+8*k],'little')-fx.OPTIONAL_HEADER.ImageBase for k in (94,385)]==[0x85950,0x85eb0]
def test(label):
 m=uc.Uc(uc.UC_ARCH_ARM64,uc.UC_MODE_ARM)
 for a,b in images.items():m.mem_map(a,(len(b)+4095)&~4095);m.mem_write(a,b)
 m.mem_map(0x100000,0x200000)
 def wr(x,v,n=8):m.mem_write(x,int(v).to_bytes(n,'little'))
 def rd(x,n=8):return int.from_bytes(m.mem_read(x,n),'little')
 def arg(i):return m.reg_read(UC_ARM64_REG_X0+i)
 obj=0x110000;desc=0x120000;pdo=0x130000;parent=0x140000;context=0x150000;adapter=0x160000
 wr(obj+0x10,0x170000);wr(obj+0xb0,pdo);wr(obj+0x17c,8 if label.startswith('sg') else 0,1);wr(obj+0x184,0x800000,4)
 profile=label.startswith('profile')
 outer=label.startswith('outer') or profile
 if outer:
  wr(obj+0x17c,12,1);wr(obj+0xa8,0x172000);wr(0x170130,0x171000)
  wr(0x171010,1,4);wr(0x171014,33,4)
  wr(0x173048,2,4);wr(W+iat(fx,'ExInitializeNPagedLookasideList'),0x180060)
  wr(adapter+0x148,0x180050)
 if profile:
  num=int(label[7]);config=0x173000;dev=0x174000
  m.mem_write(config,Path('logs/profile%d.bin'%num).read_bytes())
  wr(obj+0x17c,0,1);wr(obj+0xb0,0);wr(obj+0x184,0,4)
  wr(dev,dev+4096);wr(dev+0x90,0x172000);wr(dev+0xa0,pdo)
  for off in [0x68,0x70,0x80]:wr(dev+4096+off,0x180070)
  wr(W+0xb2eac,10,4);wr(W+0xb3330,16,4)
 extra=[];waited=[]
 wr(desc,3,4);wr(desc+20,5,4)
 wr(W+iat(fx,'IoGetDmaAdapter'),sym['IoGetDmaAdapter'])
 wr(P+iat(pci,'IoGetDmaAdapter'),sym['IoGetDmaAdapter'])
 for d in (pdo,parent):
  wr(d+0x138,d+4096);wr(d+4096+40,d+8192)
 wr(context+0x90,context+0x2000);wr(context+0x2118,parent);wr(context+32,1,4)
 wr(adapter+8,adapter+0x100);wr(adapter+0x168,0x180030)
 wr(sym['HalPrivateDispatchTable']+0x378,0x180000)
 m.reg_write(UC_ARM64_REG_X18,0x190000)
 seq=[];seen=[];references=[];sg=[];put=[];wr(adapter+0x108,0x180040)
 def hook(m,pc,n,_):
  def ret(x=None):
   if x is not None:m.reg_write(UC_ARM64_REG_X0,x)
   m.reg_write(UC_ARM64_REG_PC,m.reg_read(UC_ARM64_REG_LR))
  if pc==sym['IoGetAttachedDeviceReferenceWithTag']:
   seq.append(arg(0));return ret(arg(0)+0x400)
  if pc==sym['IopBuildAsynchronousFsdRequest']:
   assert arg(0)==27
   irp=arg(1)+0x400;wr(irp+0xb8,irp+0x200);return ret(irp)
  if pc==sym['KeWaitForSingleObject']:
   waited.append(arg(0));wr(arg(0)-16,0 if label=='pending' else 0xc00000bb,4);return ret(0)
  if pc==sym['IofCallDriver']:
   irp=arg(1);s=rd(irp+0xb8)-0x48
   assert rd(s+1,1)==8 and rd(s+8)==sym['GUID_BUS_INTERFACE_STANDARD'] and rd(s+16,4)==0x10040
   out=rd(s+24);d=arg(0)-0x400
   if label=='queryfail':return ret(0xc00000bb)
   wr(out+8,context if d==pdo else context+128);wr(out+24,0x180010)
   if label!='missing':wr(out+40,P+0x5d9e0 if d==pdo and label.startswith('pci') else 0x180020)
   return ret(0x103 if label.startswith('pending') else 0)
  if pc==0x180010:references.append(arg(0));return ret()
  if pc==0x180020:
   if profile:
    print(' WDF descriptor',num,'version',rd(arg(1),4),'width',rd(arg(1)+40,4),'length',rd(arg(1)+32,4))
    assert rd(arg(1)+40,4)==(32 if num==2 else 36) and rd(arg(1)+32,4)==0x800000
   seen.append((arg(0),rd(arg(1)+12,4)))
   wr(arg(2),0x801,4);return ret(0 if label.endswith('null') else adapter)
  if pc==0x180050:
   assert arg(0)==adapter;extra.append('alignment');return ret(1)
  if pc==0x180060:
   assert arg(4)==0x3000;extra.append('lookaside');return ret()
  if pc==0x180040:
   assert arg(0)==adapter;put.append(arg(0));return ret()
  if pc==0x180030:
   assert arg(0)==adapter and arg(3)==0x801000
   sg.append(arg(3));wr(arg(4),0x3000);return ret(0xc0000001 if label.endswith('sgfail') else 0)
  return ret()
 for a in [sym[k] for k in ('__security_push_cookie','__security_pop_cookie','_guard_check_icall_no_overrides','KeInitializeEvent','KeWaitForSingleObject','IoGetAttachedDeviceReferenceWithTag','IopBuildAsynchronousFsdRequest','IopQueueThreadIrp','IofCallDriver','ObfDereferenceObjectWithTag')]+[W+0x9e6c0,W+0x1ce8,0x180000,0x180010,0x180020,0x180030,0x180040,0x180050,0x180060,0x180070]:
  m.hook_add(uc.UC_HOOK_CODE,hook,begin=a,end=a)
 m.reg_write(UC_ARM64_REG_SP,0x2ff000);m.reg_write(UC_ARM64_REG_LR,0x1ff000)
 m.reg_write(UC_ARM64_REG_X0,obj);m.reg_write(UC_ARM64_REG_X1,desc)
 if outer:m.reg_write(UC_ARM64_REG_X2,0x173000)
 if profile:m.reg_write(UC_ARM64_REG_X1,config);m.reg_write(UC_ARM64_REG_X2,dev)
 try:m.emu_start(W+(0x52920 if profile else 0x52408 if outer else 0x52dd8),0x1ff000,count=50000)
 except Exception:print(hex(m.reg_read(UC_ARM64_REG_PC)),hex(m.reg_read(UC_ARM64_REG_LR)),seq);raise
 if outer:desc=obj+0xb8
 status=arg(0)&0xffffffff
 print(label,'queries',list(map(hex,seq)),'callback(ctx,bus)',seen,'derefs',len(references),'calculate',sg,'cached',hex(rd(desc+64)),'status',hex(status))
 assert m.reg_read(UC_ARM64_REG_PC)==0x1ff000
 assert seq==([pdo,parent] if label.startswith('pci') else [pdo])
 assert len(references)==(0 if label in ('queryfail','pendingfail') else len(seq))
 assert len(sg)==int(label.startswith('sg') or outer)
 assert status==(0 if label in ('profile2','profile4','custom','pci','sg','outer','pending') else 0xc0000001)
 assert rd(desc+64)==(adapter if not status or label=='outer-sgfail' or label=='sgfail' else 0)
 if profile and status:assert len(put)==1
 assert len(waited)==int(label.startswith('pending'))
 if profile and not status:
  # KmdfLibrary slot 385, handle for mock type 0x1400, no verifier.
  wr(obj+8,0x1400,2)
  for direction in (1,0):
   m.reg_write(UC_ARM64_REG_LR,0x1ff000);m.reg_write(UC_ARM64_REG_X0,0x1701c0)
   m.reg_write(UC_ARM64_REG_X1,(~obj)&0xfffffffffffffff8);m.reg_write(UC_ARM64_REG_X2,direction)
   m.emu_start(W+0x85eb0,0x1ff000,count=200)
   assert m.reg_read(UC_ARM64_REG_PC)==0x1ff000 and arg(0)==adapter and len(references)==1
   print(' WDF slot385 after bus dereference direction',direction,'adapter',hex(arg(0)))
 # Feed the resulting descriptor to the actual WDF cleanup function, twice.
 for i in range(2):
  m.reg_write(UC_ARM64_REG_LR,0x1ff000);m.reg_write(UC_ARM64_REG_X0,obj);m.reg_write(UC_ARM64_REG_X1,desc)
  m.emu_start(W+(0x530c8 if outer else 0x52838),0x1ff000,count=100)
  assert m.reg_read(UC_ARM64_REG_PC)==0x1ff000 and rd(desc+64)==0
 assert len(put)==int(not status or label.endswith('sgfail'))
 assert extra==(['alignment','lookaside'] if label in ('outer','profile2','profile4') else [])
 print(' cleanup calls',len(put),'framework',extra)
for label in ('pending','pendingfail','custom','pci','queryfail','missing','null','pci-null','sg','sgfail','outer','outer-sgfail','profile2','profile4','profile2-sgfail','profile4-sgfail'):test(label)
