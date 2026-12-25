"""Isolated offline Windows ARM64 compatibility tests. No live kernel, device, or firmware writes."""
from trace import *
import unicorn as u,struct
from unicorn.arm64_const import UC_ARM64_REG_X0 as X,UC_ARM64_REG_SP as SP,UC_ARM64_REG_LR as LR,UC_ARM64_REG_PC as PC
from pathlib import Path
assert hashlib.sha256(p.__data__).hexdigest()=='db0c8b367c1927eb4d39d922cb54da4621e9b3c241e2655d33c5ecd46719aa13'

mode=sys.argv[1]
assert re.fullmatch('[a-z0-9-]+',mode)
ver=pefile.PE(fn).VS_FIXEDFILEINFO[0]
assert (ver.FileVersionMS,ver.FileVersionLS)==(10<<16,(26100<<16)|9457)
print('Windows ARM64 10.0.26100.9457',u.__version__)
qc="qc" in mode
csrt=0x180000; sm=0x15000000
parent=Path(os.environ['kl']).parent
def table(x):
 x=bytearray(x)
 struct.pack_into('<I',x,4,len(x));x[9]=0;x[9]=-sum(x)&255
 return bytes(x)
ka=table((parent/'IORT.aml').read_bytes())
cs=table((parent/'CSRT.aml').read_bytes())
assert len(cs)==47162 and len(ka)==4436
folder=Path(os.environ['ac']).parent
ap=(folder/'acpi/APIC.aml').read_bytes()
assert len(ap)==752 and ap[708:710]==bytes([15,20]) and ap[728:730]==bytes([13,24])
assert ap[728:]==struct.pack('<BBHIQIHH',13,24,0,0,0x17110000,1,16,800)
if 'positive' not in mode:ap=table(ap[:708]+ap[728:])
# In-memory only. Use SM8475 DT's first 75 CB interrupts for a modeled parser test.
import re
dt=(Path(os.environ['stock_dts'])).read_text()
irq=[int(x,0) for x in dt.split('apps-smmu@15000000 {',1)[1].split('\n\t\t\tinterrupts = <',1)[1].split('>',1)[0].split()]
assert irq[0:3]==[0,65,4]
intr=list(zip(irq[::3],irq[1::3],irq[2::3]))
print("DT GSI global + contexts",len(intr),intr[0],intr[1],intr[75])
def candidate(n):
 node=bytearray(ka[48:48+76])
 struct.pack_into('<H',node,1,76+n*8);struct.pack_into('<I',node,44,n)
 for k,spi,fl in intr[1:n+1]:
  assert k==0 and fl==4
  node+=struct.pack('<II',spi+32,0)
 root=bytearray(ka[1168:1204])
 struct.pack_into('<H',root,1,56);struct.pack_into('<I',root,8,1)
 root[16:28]=bytes(12);root[32]=32
 root+=struct.pack('<5I',256,0,0x1c01,48,0)
 h=bytearray(ka[:48]);struct.pack_into('<I',h,36,2)
 return table(h+node+root)

nm=[(b'\\_SB.UFS0',[0xe0]),(b'\\_SB.MDP0',[0x2800,0x2802,0x2c00,0x2c02])]
io=bytearray(candidate(75))
for name,sids in nm:
 node=bytearray(ka[0xf58:0xf95]);node[29:]=name+bytes(32-len(name))
 node[20:28]=bytes(8);node[28]=36;struct.pack_into('<I',node,8,len(sids))
 for index,sid in enumerate(sids):node+=struct.pack('<5I',index,0,sid,48,0)
 struct.pack_into('<H',node,1,len(node));io+=node
struct.pack_into('<I',io,36,4)
def local(x):
 x[10:24]=b'QCOM  K60LAB21';struct.pack_into('<I',x,24,0x8475)
 return table(x)
io=local(io)
# Single experimental unit, no physical clock or secure control registers
unit=bytearray(96);struct.pack_into('<IIIQ',unit,0,0,1,1,sm)
entries=[]
for group,ids,bank in [(1,[0xe0],74),(2,nm[1][1],3),(3,[0x1c01],5)]:
 for sid in ids:
  entries.append(struct.pack('<HHHBBH',sid,1,(2 if 'scan' in mode else 0) if ('type1' in mode or ('mix' in mode and group==3)) else int("plain" not in mode),group,1 if ('type1' in mode or ('mix' in mode and group==3)) else 2,bank))
struct.pack_into('<III',unit,84,10,len(entries),96)
unit+=b''.join(entries)
struct.pack_into('<I',unit,0,len(unit))
desc=bytearray(72);desc[4:16]=cs[0x78:0x84];desc+=unit
struct.pack_into('<I',desc,0,len(desc));struct.pack_into('<II',desc,16,1,72)
grp=bytearray(cs[0x5c:0x74])+desc
struct.pack_into('<I',grp,0,len(grp))
cs=local(bytearray(cs[:36])+grp)
if 'bad' in mode:
 c=bytearray(cs);struct.pack_into('<H',c,66,2);cs=table(c)
if 'positive' not in mode:
 for name,t in [('MADT',ap),('IORT',io)]+([('CSRT-'+mode,cs),('CSRT-type2',cs)] if mode=='qc' else [('CSRT-'+mode,cs)] if qc else []):
  Path('tables/'+name+'.bin').write_bytes(t)
assert not sum(io)%256 and not sum(ap)%256
new=True
assert not ({x+32 for k,x,fl in intr} & set(range(800,816)))
h=pefile.PE(os.path.join(os.environ['pe'],'hal.dll'))
assert p.FILE_HEADER.Machine==h.FILE_HEADER.Machine==0xaa64
exports=h.DIRECTORY_ENTRY_EXPORT.symbols
assert len(exports)==76 and all(e.forwarder.startswith(b'ntoskrnl.') for e in exports)
print(folder.name, 'APIC SHA256', hashlib.sha256(ap).hexdigest(), '76 HAL exports -> ntoskrnl')
events=[];registered=[];maps=[];ptr=0x200000
a=u.Uc(u.UC_ARCH_ARM64,u.UC_MODE_ARM)
a.mem_map(B,(p.OPTIONAL_HEADER.SizeOfImage+4095)&~4095);a.mem_write(B,p.get_memory_mapped_image())
a.mem_map(0x100000,0x900000)
end=0x101000;apic=0x110000;iort=0x1a0000;out=0x112000;reg=0x120000;dist=0x130000;ctx=0x140000
a.mem_write(apic,ap);a.mem_write(iort,io);a.mem_write(csrt,cs)
a.mem_map(sm,0x100000);a.mem_map(0x1000000,0x10000)
writes=[];registered_io=[]
fault_handlers=[]
def record(mu,t,address,size,value,unused):
 writes.append((address-sm,size,value))
 pc=mu.reg_read(PC);aud.record(step,pc-B,loc(pc),address-sm,size,value)
a.hook_add(u.UC_HOOK_MEM_WRITE,record,begin=sm,end=sm+0xfffff)

def write(addr,n,w=8):a.mem_write(addr,n.to_bytes(w,'little'))
def get(addr,w=8):return int.from_bytes(a.mem_read(addr,w),'little')
def arg(i):return a.reg_read(X+i)
def stub(mu,addr,size,fn):
 global ptr
 ret=arg(0) if fn.startswith("__security_") else 0
 if fn=="ExtEnvRegisterIommuFaultHandler":fault_handlers.append(tuple(arg(i) for i in range(6)))
 if fn=="HalpInterruptRegisterLine":
  if get(arg(0)+12,4)==7:registered.append((get(arg(0)+4,4),get(arg(0)+8,4)))
 elif fn=="ExtEnvGetAcpiTable":
  k=arg(0).to_bytes(4,'little').decode();events.append(k)
  ret={'APIC':apic,'IORT':iort if present else 0,'CSRT':csrt if qc else 0}[k]
 elif fn=='ExtEnvMapIoSpace':
  maps.append(arg(0))
  if sm<=arg(0)<sm+0x100000:write(arg(3),arg(0))
  elif arg(0) in [0x17c02c,0x3da0000,0x3d96004,0x3d96000]:write(arg(3),0x1000000+(arg(0)&0xffff))
  else:write(arg(3),arg(0) if 0x17180000<=arg(0)<0x17380000 else {0x17140000:reg,0x17100000:dist}[arg(0)])
 elif fn=='ExtEnvAllocateMemory':
  write(arg(2),ptr);ptr+=(arg(1)+0xfff)&~0xfff
 elif fn=='ExtEnvRegisterIommu':
  events.append('register');registered_io.append(get(arg(0)+8))
  if arg(2):write(arg(2),ctx)
 elif fn=='__memcpy_default':
  a.mem_write(arg(0),bytes(a.mem_read(arg(1),arg(2))));ret=arg(0)
 else:assert fn in ignore
 a.reg_write(X,ret);a.reg_write(PC,a.reg_read(LR))
ignore='ExtEnvFreeMemory HalpGicGetFirmwareReservedSgiLines __security_push_cookie __security_pop_cookie HalpUnmapVirtualAddress ExtEnvInitializeSpinLock HalpDmaAlwaysReserveLogicalAddressRangeInternal HalRegisterPermanentAddressUsage HalpGic3RegisterIoUnit HalpAcquireHighLevelLock HalpReleaseHighLevelLock'.split()
for fn in ignore+' ExtEnvRegisterIommu ExtEnvAllocateMemory ExtEnvMapIoSpace ExtEnvGetAcpiTable __memcpy_default'.split():
 a.hook_add(u.UC_HOOK_CODE,stub,fn,begin=sym[fn],end=sym[fn])
# Unicorn lacks LDAPRB W12,[X11]. Single-thread model, read the actual global byte.
def ldaprb(mu,addr,size,_):a.reg_write(X+12,get(arg(11),1));a.reg_write(PC,addr+4)
adr=sym["HalpGic3Discover"]+0xd4
a.hook_add(u.UC_HOOK_CODE,ldaprb,begin=adr,end=adr)
def run(fn,*args,limit=350000):
 a.reg_write(SP,0x9ff000);a.reg_write(LR,end)
 for j,k in enumerate(args):a.reg_write(X+j,k)
 try:a.emu_start(sym[fn],end,count=limit)
 except Exception:
  print('PC',hex(a.reg_read(PC)-B),events);raise
 pc=a.reg_read(PC)
 assert pc==end,hex(pc)
 return arg(0)&0xffffffff,pc
def rd(mu,t,addr,n,val,_):
 if addr-reg not in [0x88,0x90]: events.append('%x/%d'%(addr-reg,n))
a.hook_add(u.UC_HOOK_MEM_READ,rd,begin=reg,end=reg+0xfff)
def snapshot(collection=8):
 a.mem_write(reg,bytes(0x10000))
 write(reg,0x80000000,4);write(reg+4,0x47000070,4);write(reg+0xffe8,0x30,4);write(reg+8,0x150003e731)
 write(reg+0x100,(1<<56)|(7<<48));write(reg+0x108,(4<<56)|((collection-1)<<48))
 write(reg+0x80,(7<<59)|(1<<10))
 assert ((get(reg+8)>>13)&31)+1==32 and ((get(reg+8)>>8)&31)+1==8
write(dist+0xffe8,0x30,4) # Distributor PIDR2 unreported, modeled v3
write(dist+4,0x016b001f,4)
def alloc(mu,addr,size,fn):
 global ptr
 if fn=='memset':
  a.mem_write(arg(0),bytes([arg(1)])*arg(2));ret=arg(0)
 else:
  ptr=(ptr+arg(2)-1)&-arg(2);write(arg(4),ptr);write(arg(5),ptr);ptr+=arg(1);ret=0
  assert ptr<0x980000
 a.reg_write(X,ret);a.reg_write(PC,a.reg_read(LR))
for fn in ('ExtEnvAllocatePhysicalMemory','memset'):a.hook_add(u.UC_HOOK_CODE,alloc,fn,begin=sym[fn],end=sym[fn])
ignore.extend(['HalpInterruptRegisterLine','_alloca_probe'])
for fn in ignore[-2:]:a.hook_add(u.UC_HOOK_CODE,stub,fn,begin=sym[fn],end=sym[fn])
host=0x160000;line=0x161000
present='base' not in mode
snapshot()
status,_=run('HalpGic3Discover',0)
print('GIC discover',hex(status),events,'LPI',get(sym['HalpGic3LpiSupported'],1),'required',get(sym['HalpGic3ItsRequired'],1),list(map(hex,maps)))
if 'positive' in mode and present:
 assert 0x17140000 in maps and status==0 and get(sym["HalpGic3LpiSupported"],1)==get(sym["HalpGic3ItsRequired"],1)==1
 sys.exit()
assert status==0 and not get(sym['HalpGic3LpiSupported'],1) and not get(sym['HalpGic3ItsRequired'],1) and ('positive' in mode or 0x17140000 not in maps)
# Supply the modeled controller context with GICD_TYPER-derived IRQ limit.
a.mem_write(host,bytes(0x200))
write(host+0x30,min(1020,((get(dist+4,4)&31)+1)*32),4)
write(host+0x40,apic)
status,_=run('HalpGic3DescribeLines',host)
assert status==0 and registered==([(800,816)] if new else [])
print('PASS HalpGic3DescribeLines: type 7 MSI ranges [start,end)',registered)
write(line+0x18,7,4)
for intid in range(800,816):
 write(line+0x20,intid,4)
 write(out,0);write(out+8,0)
 status,_=run('HalpGic3GenerateMessage',host,line,out,out+8)
 if new:
  assert status==0 and get(out)==0x17110040 and get(out+8)==intid
 else:
  assert status!=0

assert bytes(a.mem_read(apic,len(ap)))==ap and 0x17110000 not in maps
print('PASS 16/16', 'address/data pairs' if new else 'control rejections', 'mapped',list(map(hex,maps)))
def acq(mu,addr,size,tup):
 dst,src,length=tup
 mu.reg_write(X+dst,get(arg(src),length));mu.reg_write(PC,addr+4)
for f,delta,args in [('SmmupV2EnableIommu',0x104,(8,8,8)),('SmmupV2EnableIommu',0x184,(8,8,8)),('SmmupV2ConfigCb',0x1c,(2,8,8)),('SmmupV2ConfigSmr',0x10,(8,11,1))]:
 loc=sym[f]+delta;a.hook_add(u.UC_HOOK_CODE,acq,args,begin=loc,end=loc)
for fn in ['ExtEnvRegisterIommuFaultHandler','RtlGetInterruptTimePrecise']:
 ignore.append(fn);a.hook_add(u.UC_HOOK_CODE,stub,fn,begin=sym[fn],end=sym[fn])
import collections
slots=113
active=[(0,0xe0,0,74,0x10000,0x18612300),(3,0x2800,0x402,3,0x1f000,0xe0),(4,0x1c01,0,5,0x1f300,0x27)]
for off,val in [(0,0x200406),(32,0x4c017e71),(36,0x6000004b),(40,0x5111),(60,0x24)]:write(sm+off,val,4)
assert (get(sm+32,4)>>28)&7==4 and get(sm+36,4)&255==75
assert (get(sm+32,4)&255)==113 and not (get(sm+36,4)>>16)&255
# Model the two existing UEFI leaves only; pool location unknown.
a.mem_map(0x90000000,0x6000)
for i,va in enumerate((0x90005000,0x17150000)):
 l2=0x90001000+i*8192;l3=l2+4096
 write(0x90000000+(va>>30)*8,l2|3)
 write(l2+((va>>21)&511)*8,l3|3)
 write(l3+((va>>12)&511)*8,va|(3<<53)|0xc40|(0x203 if i else 0x307))
for i,sid,mask,cb,attr,ctlr in active:
 for off,val in [(0x800+i*4,0x80000000|(mask<<16)|sid),(0xc00+i*4,cb),(0x1000+cb*4,attr),(0x1800+cb*4,1),(0x80000+4096*cb,ctlr)]:write(sm+off,val,4)
for off,val in [(0x10,0x38070),(0x20,0x90000000),(0x24,5<<16),(0x30,0x80a03520),(0x38,0xff00)]:write(sm+0x85000+off,val,4)
from audit import Audit
aud=Audit(mode,{i:get(sm+i,4) for i in range(0,0x2000,4)},active)
for cb in range(75):
 for off in range(0,64,4):
  x=0x80000+4096*cb+off;aud.orig[x]=aud.r[x]=get(sm+x,4)
calls=collections.Counter()
# Record the actual instructions at the CBAR type filter and the SMR sweep.
def at_filter(mu,addr,n,_):
 if addr==B+0x4b7584:
  print('CBAR filter',step,'slot',arg(22),'CBAR',hex(get(mu.reg_read(SP)+24,4)),'type',arg(26)>>16,'next',('consider' if arg(26) in (0,0x30000) else 'skip'))
 else:
  calls['scan-'+step]+=1
for site in (0x4b7584,0x4b7544):
 assert p.get_data(site,4)
 a.hook_add(u.UC_HOOK_CODE,at_filter,begin=B+site,end=B+site)
step='discover'
mon='ExtDiscoverSmmu SmmupProcessIortTable SmmupV2QcCreateInitDevices SmmupV2QcGetFirmwareSourceIdAttributes SmmuV2QcInitializeFirmwareDomain SmmupV2AttachDeviceDomain SmmupV2EnableIommu SmmupV2ConfigCb SmmupV2ConfigSmr SmmupV2CreateDevice SmmupV2QcAddInitDevice SmmupV2QcGetInitDevice SmmupV2FlushDomainTb SmmupV2CompleteFlush'.split()
def enter(mu,addr,n,fn):
 calls[fn]+=1
 if calls[fn]<=2 or fn in mon[:7]:
  print('entry',step,fn,'caller_return',hex(mu.reg_read(LR)-B) if mu.reg_read(LR)!=end else 'harness')
 if fn=='SmmupV2EnableIommu':
  tags=get(arg(0)+0x208);cbs=get(arg(0)+0x1e0)
  print('shadow',step,'SMR valid/keep/type',[(i,get(tags+24*i,1),get(tags+24*i+1,1),get(tags+24*i+16,4)) for i in (0,3,4)],'CB flag/domain',[(i,get(cbs+16*i,1),bool(get(cbs+16*i+8))) for i in (74,3,5)])
for fn in mon:
 a.hook_add(u.UC_HOOK_CODE,enter,fn,begin=sym[fn],end=sym[fn])
def loc(pc):
 f=keys[bisect.bisect_right(keys,pc)-1];return rev[f]+'+'+hex(pc-f)
def invalid(mu,t,addr,n,val,_):
 print('unmapped',hex(addr),loc(mu.reg_read(PC)),loc(mu.reg_read(LR)));return False
a.hook_add(u.UC_HOOK_MEM_INVALID,invalid)
reads=[]
a.hook_add(u.UC_HOOK_MEM_READ,lambda mu,t,x,n,val,_:reads.append(x-sm),begin=sm,end=sm+0xfffff)
st=run('HalpIommuRegisterBuiltinPlugins',0)[0] if 'raw' not in mode else 0
kind=get(sym['SmmupInterfaceMode'],4)
selected=get(sym['SmmupIsQcClientPlatform'],1)
print('DISCOVERY',mode,hex(st),'platform',selected,'interface',kind,'controllers',registered_io,'events',events)
assert selected==int(qc and 'bad' not in mode) and not st
qc=bool(selected)
assert not registered_io and calls["SmmupProcessIortTable"]==int(not qc and 'raw' not in mode)
if "model" not in mode:
 assert not writes;aud.close();sys.exit()
# Counterfactual external interface selection ONLY. No internal reservation flags.
step="explicit-parser"
if 'raw' not in mode:
 kind=2;write(sym["SmmupInterfaceMode"],kind,4)
else:assert not kind
st=run("SmmupProcessIortTable",iort)[0]
print("explicit mode boundary",kind,hex(st),registered_io,hex(get(sym["SmmupInitStatus"])))
assert len(registered_io)==1
ctl=registered_io[0]
assert get(ctl+0x100)==sm and rev[get(ctl+0x30)]==('SmmuV2QcInitializeIommu' if qc else 'SmmuV2InitializeIommu')
assert get(ctl+0x1ac,4)==slots and get(ctl+0x1b0,1)==75
for seg,rid in [(0,0),(0,0xff),(0,256),(0,257),(0,264),(1,256)]:
 dev=0x170000
 write(dev+8,seg,2);write(dev+12,rid,2);write(out,0)
 st,_=run('SmmupConstructPciSourceId',ctl,dev,out,0,0)
 sid=get(get(out)+20,4) if get(out) else None
 print('lookup',seg,hex(rid),hex(st),hex(sid) if sid!=None else '-')
 assert (st,sid)==((0,0x1c01) if 'kailua' not in mode and (seg,rid)==(0,256) else (0xc0000225,None))
print("handler",rev[get(ctl+0x30)],'caps',hex(get(ctl+16)))
assert get(ctl+16)&0x190==0x80
sources=[]
for name,sids in nm:
 dev=0x178000;write(dev+8,dev+0x40);a.mem_write(dev+0x40,name+b'\0');write(out,0)
 st=run("SmmupConstructAcpiSourceId",ctl,dev,out,0,0)[0]
 ptr1=get(out);sources.append(ptr1)
 assert not st and get(ptr1+16,4)==len(sids)
 ranges=[(get(ptr1+20+i*8,4),get(ptr1+24+i*8,4)) for i in range(len(sids))]
 print(name,ranges);assert ranges==[(s,1) for s in sids]
a.mem_write(out,bytes(40));write(out+8,2 if 'legacy' not in mode else 1)
assert run("SmmuV2ConfigureSettings",ctl,out,0)[0]==0
assert not writes
if "dma" in mode:
 import dma
 pt,root=dma.exercise_setup(globals())
def domain(group):
 d=0x190000+group*0x400
 # OS caller supplies stage-2 domain, nonzero VMID, PA width and TTBR of isolated empty table
 for off,n,width in [(0,1,4),(4,2,4),(10,group,2),(12,group+10,4),(16,1,1),(17,36,1),(64,2,1),(65,32,1),(72,0x800000+group*4096,8)]:
  write(d+off,n,width)
 if group==3 and "dma" in mode:
  global wifi_domain
  wifi_domain=d;write(d+72,root)
 st=run('SmmuV2QcAllocateDomain',ctl,d,0,0)[0];assert not st
 return d
def init_fw():
 global step
 for group in (1,2,3):
  step='FW'+str(group);d=domain(group)
  st=run('SmmuV2QcInitializeFirmwareDomain',ctl,d)[0]
  assert not st
  print(step,hex(st),'allocated cb',hex(get(d+80,4)),'writes so far',len(writes))
def adopt():
 global step
 for group in (1,2,3):
  step='adopt'+str(group)
  dev=0x179000+group*256
  if group==3:
   write(dev,1,4);write(dev+12,256,2)
  else:
   write(dev,2,4);write(dev+8,dev+64);a.mem_write(dev+64,nm[group-1][0]+bytes(1))
  write(out,0)
  st=run('SmmuV2QcCreateDevice',ctl,dev,4,0,out,0)[0]
  print('adoption flag4',group,hex(st),hex(get(out)))
for warm in ([1] if 'fresh' in mode else [0,1]):
 for ph in range(3 if warm and 'retain' in mode else 0,5):
  if ph==3 and (not warm or 'fresh' in mode):
   for sid,count in [(0xe0,1),(0x2800,1),(0x2800,0x403),(0x1c01,1)]:
    a.mem_write(out,bytes(16))
    st=run('SmmupV2ReadCurrentConfig',ctl,(count<<32)|sid,out,out+4,out+8)[0]
    print('match',hex(sid),hex(count),hex(st),get(out,4),get(out+4,4))
  if ph==3 and not warm and "s1" in mode and qc:
   import s1
   s1.test(globals())
  if ph==3 and not warm and 'adopt' in mode:adopt()
  if ph==3 and not warm and 'fw' in mode:
   print('Counterfactual: S2TS=0; only exercising callback code, no S2 hardware support')
   init_fw()
  step=('resume' if warm else 'cold')+str(ph)
  k=len(writes)
  st=run(rev[get(ctl+0x30)],ctl,ph,warm,0)[0]
  print("phase",step,hex(st),len(writes)-k)
  if ph==4 and not warm and "s1" in mode and not qc:
   import s1
   s1.test(globals())
  if ph==4 and not warm and "dma" in mode:dma.exercise(globals())
  if st:break
 if st:break
 if not st:
  pairs=[]
  for i in range(800,816):
   write(line+0x20,i,4);write(out,0);write(out+8,0)
   assert run("HalpGic3GenerateMessage",host,line,out,out+8)[0]==0
   pairs.append((get(out),get(out+8)))
  assert pairs==[(0x17110040,i) for i in range(800,816)]
  print("MSI after",'resume4' if warm else 'cold4',len(pairs),hex(pairs[0][0]),hex(pairs[0][1]),hex(pairs[-1][1]))
assert aud.n==len(writes)
assert st==(0xc0000225 if 'scan' in mode else 0)
assert not any(x in maps for x in (0x17110000,0x17140000))
assert not any(0x800+4*113<=x<0xc00 or 0xc00+4*113<=x<0x1000 for x,n,val in writes)
assert all(get(sm+offset,4)==value for offset,value in [(32,0x4c017e71),(36,0x6000004b),(40,0x5111),(60,0x24)])
print('MSI registration preserved',registered,'SMMU MMIO reads',len(reads),'maps',sorted(set(map(hex,maps))))
assert registered==[(800,816)]
if 'scan' in mode:assert calls['scan-cold2']==113
print(calls)
aud.close()
