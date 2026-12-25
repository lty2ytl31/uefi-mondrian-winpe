"""Native translation-table operations; synthetic OS memory and modeled device TLB."""
def exercise_setup(env):
 a=env['a'];sym=env['sym'];run=env['run'];get=env['get'];arg=env['arg']
 u=env['u'];PC=env['PC'];LR=env['LR'];X=env['X']
 next_va=0x700000
 def helper(mu,pc,n,name):
  nonlocal next_va
  ret=0
  if name=='HalpMmAllocCtxAlloc':
   ret=next_va;next_va+=(arg(1)+4095)&~4095;assert next_va<0x790000
  if name=='MmGetPhysicalAddress':ret=arg(0)
  if name=='_guard_check_icall_no_overrides':
   assert arg(15) in [sym['SmmuSlConfigure'+s+'PhysicalPte'] for s in ('Intermediate','Leaf')]
   ret=arg(0)
  mu.reg_write(X,ret);mu.reg_write(PC,mu.reg_read(LR))
 for fn in ['HalpMmAllocCtxAlloc','MmGetPhysicalAddress','KeAcquireSpinLockRaiseToDpc','_guard_check_icall_no_overrides','HalpIommuFlushPhysicalPtesFromCacheSize']:
  a.hook_add(u.UC_HOOK_CODE,helper,fn,begin=sym[fn],end=sym[fn])
 pt=0x197000
 assert run('HalpIommuInitializeDmarPageTable',6,3,3,0,0,0,pt)[0]==0
 root=get(pt+0x10)
 print('DMAR root',hex(root),'levels',get(pt+24,4),'indices',[get(pt+36+j*4,4) for j in range(3)])
 assert root==0x700000
 return pt,root

def exercise(e):
 run,get,write,a,sm,ctl,pt,root,dom=[e[k] for k in ('run','get','write','a','sm','ctl','pt','root','wifi_domain')]
 cb=get(dom+80,4);base=sm+0x80000+4096*cb
 assert get(base,4)&1 and get(base+0x20)==root
 assert get(base+0x30,4)&0x700ff==0x10060
 routes=[get(sm+0xc00+i*4,4) for i in range(113) if get(sm+0x800+i*4,4)==0x80001c01]
 assert routes==[cb],routes
 print('Wi-Fi native route',routes,hex(get(base+0x30,4)),hex(get(base+0x20)))
 tlb={};size=0x199000;token=0x199100;poll=[]
 def status(mu,t,addr,n,val,_):
  if e['step']=='dma-sync':
   busy=int(len(poll)%3!=2);write(addr,busy,4);poll.append(busy)
 a.hook_add(e['u'].UC_HOOK_MEM_READ,status,begin=sm+0x74,end=sm+0x77)
 def sync():
  e['step']='dma-sync';k=len(e['writes']);n=len(poll)
  run('SmmuV2QcFlushDomainTb',ctl,dom,token)
  run('SmmuV2QcCompleteFlush',ctl,token)
  ops=e['writes'][k:]
  print('flush',ops,'sTLBGSTATUS',poll[n:])
  assert ops==[(0x64,4,13),(0x70,4,0)] and poll[n:]==[1,1,0]
  tlb.clear()
 def walk(iova,perm=1,cache=True):
  if not 0<=iova<2**32:return 'width'
  k=iova>>12
  if not cache or k not in tlb:
   q=root
   for shift in (30,21,12):
    v=get(q+((iova>>shift)&511)*8)
    if v&3!=3:return 'fault'
    q=v&0xfffffffff000
   assert v&1024 and q<2**36
   if cache:tlb[k]=v
  else:v=tlb[k]
  if not (v>>6)&perm:return 'permission'
  return (v&0xfffffffff000)+(iova&4095)
 io=0x401ff000;pa=0x123456000
 for adr in (0,io,io+4096,0x17110040,0x17100000,0x17180000,0x17150040,root,0xfffff000):
  assert walk(adr)=='fault'
 for rights in [1,2,3]:
  e['step']='dma-map'
  st=run('HalpIommuMapLogicalRange',0,pt,rights,pa,8192,io)[0]
  print('map',rights,hex(st),walk(io),walk(io+8191,2));assert st==0
  sync()
  for perm in (1,2):
   for off in (0,4095,4096,8191):
    assert walk(io+off,perm)==(pa+off if rights&perm else 'permission')
  for adr in (io-1,io+8192,0x17110040,0x17100000,0x17180000,0x17150040,root):
   assert walk(adr)=='fault'
  assert walk(io+2**32)=='width'
  e['step']='dma-unmap';write(size,8192)
  run('HalpIommuUnmapLogicalRange',pt,size,io)
  assert get(size)==8192
  assert walk(io,rights,False)=='fault' and walk(io,rights)==pa
  print('negative control stale simulated TLB before sync',hex(walk(io,rights)))
  sync()
  assert all(walk(io+k)=='fault' for k in (0,4095,4096,8191))
 print('PASS native 3-level 4K map/unmap, 36-bit PA, 3 permissions, 6 invalidation/sync sequences. Faults and TLB simulated.')
