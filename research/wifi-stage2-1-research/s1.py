"""Stage 1 domain caller. PTE construction and walk are software models, not Windows services."""
def test(e):
 run,get,write,a,sm,ctl,out=[e[k] for k in ('run','get','write','a','sm','ctl','out')]
 d=0x194000;dev=0x17a000;root=0x880000
 # Public callback inputs inferred from the local kernel's loads. No CB/SMR allocation is injected.
 for offset,val,n in [(0,0,4),(4,2,4),(16,1,1),(17,36,1),(24,1,1),(28,0xff00,4),(40,root,8),(56,32,1),(57,32,1),(60,0x23,4)]:
  write(d+offset,val,n)
 e['step']='S1'
 prefix='SmmuV2Qc' if e['qc'] else 'SmmuV2'
 st=run(prefix+'AllocateDomain',ctl,d,0,0)[0]
 print('S1 standalone AllocateDomain',hex(st))
 if e['kind']==2:
  assert st==0xc0000001
  return
 assert not st
 write(dev,1,4);write(dev+12,0x100,2);write(out,0)
 assert run(prefix+'CreateDevice',ctl,dev,0,0,out,0)[0]==0
 device=get(out)
 st=run(prefix+'AttachDeviceDomain',ctl,device,d)[0]
 cb=get(d+0x50,4);print('S1 attach',hex(st),cb);assert not st and cb<75
 bank=sm+0x80000+cb*4096
 print('S1 CBAR, SCTLR, TCR2, TCR, TTBR0',*[hex(get(x,4)) for x in (sm+4096+cb*4,bank,bank+16,bank+48)],hex(get(bank+32)))
 assert get(sm+4096+cb*4,4)>>16&3==1 and get(bank,4)&1 and get(bank+16,4)&7==1
 assert get(bank+32)&0xfffffffff000==root and get(bank+48,4)&63==32
 assert [get(sm+0xc00+4*i,4) for i in range(113) if get(sm+0x800+4*i,4)==0x80001c01]==[cb]
 tlb={}
 def sync():
  k=len(e['writes']);n=len(e['reads'])
  run(prefix+'FlushDomainTb',ctl,d,0)
  run(prefix+'CompleteFlush',ctl,0)
  ops=e['writes'][k:]
  assert ops==[(bank-sm+0x618,4,0),(0x70,4,0)] and 0x74 in e['reads'][n:]
  print('S1 invalidate + sync',ops,'status read');tlb.clear()
 def walk(iova,wr=False):
  if not 0<=iova<2**32:return 'width'
  key=iova>>12
  if key not in tlb:
   q=root
   for shift in [30,21,12]:
    desc=get(q+8*((iova>>shift)&511))
    if desc&3!=3:return 'fault'
    q=desc&0xfffffffff000
   if q>=2**36:return 'address-size'
   if not desc&1024:return 'AF'
   tlb[key]=desc
  v=tlb[key]
  if wr and v&128:return 'permission'
  return (v&0xfffffffff000)+(iova&4095)
 addr=0x40400000;pa=0x123456000
 # synthetic OS-owned normal-RAM pages, no hardware access
 write(root+8,root+4096+3);write(root+4096+16,root+8192+3)
 for ro in (True,False):
  assert walk(addr)=='fault'
  write(root+8192,pa|(3<<53)|0xd47|(int(ro)<<7));sync()
  assert walk(addr)==pa and walk(addr+4095,True)==('permission' if ro else pa+4095)
  for other in [0,addr-1,addr+4096,0x17100000,0x17110040,0x17150040,0x17180000,root,0xfffff000]:
   assert walk(other)=='fault'
  assert walk(addr+2**32)=='width'
  write(root+8192,0);assert walk(addr)==pa
  sync();assert walk(addr)=='fault'
 write(root+8192,(1<<36)|0xd47);assert walk(addr)=='address-size'
 write(root+8192,0)
 print('PASS simulated S1 isolated 4K >4GiB RO/RW, bounds, stale control and revocation; native flush only')
 # Kernel-supplied registered handler, test error decoding with a synthetic TF.
 e['step']='S1-fault'
 fh=[x for x in e['fault_handlers'] if x[3]==ctl and x[0]==e["intr"][cb+1][1]+32]
 assert len(fh)==1,fh
 gsi,_,handler,context,_,_=fh[0];index=cb
 assert handler==e['sym']['SmmupV2FlushDomainTb']+0x88
 e['sym']['CBfault']=handler
 for off,args in [(0xec,(3,8,8)),(0x2dc,(8,8,1))]:
  loc=handler+off-0x88
  a.hook_add(e['u'].UC_HOOK_CODE,e['acq'],args,begin=loc,end=loc)
 assert run('SmmuV2ConfigureDeviceFaultReporting',ctl,device,1)[0]==0
 def fault(val):
  # Modeled response only; device side FSR, FAR, FSYNR and GR1 CBFRSYNRA
  write(bank+0x58,val,4);write(bank+0x60,addr);write(bank+0x68,16,4)
  write(sm+0x1400+4*cb,0x1c01,4)
  for k in [0x58,0x60,0x64,0x68]:e['aud'].r[bank-sm+k]=get(bank+k,4)
  e['aud'].r[0x1400+4*cb]=0x1c01
  write(out,0);a.mem_write(out+16,bytes(64))
  st=run('CBfault',index,context,out,out+16)[0]
  print('handler GSI',gsi,'FSR',hex(val),'handled',st,'dev',hex(get(out)),'FAR',hex(get(out+24)),'SID',hex(get(out+40,4)))
  return st
 assert fault(0x400)==0
 assert walk(addr)=='fault'
 assert fault(0x402)==1 and get(out)==device and get(out+24)==addr and get(out+40,4)==0x1c01
