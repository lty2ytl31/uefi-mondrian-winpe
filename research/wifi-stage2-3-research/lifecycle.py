"""Unmodified instructions in Unicorn, mock WDF, allocator and BAR. No live kernel or I/O."""
from driver import *
from domain import MockS1
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_SP as SP, UC_ARM64_REG_LR as LR, UC_ARM64_REG_PC as PC, UC_ARM64_REG_FP as FP
import csv
traces=open('logs/edges.tsv','w')
journal=open('logs/entries.tsv','w')
print('case','base','call','target','count',sep='\t',file=traces)
print('case','base','entry','stop','boundary',sep='\t',file=journal)
def test(case,base):
 print('CASE',case,hex(base))
 m=uc.Uc(uc.UC_ARCH_ARM64,uc.UC_MODE_ARM)
 m.mem_map(B,(len(buf)+4095)&~4095);m.mem_write(B,buf)
 m.mem_map(0x100000,0x3000000)
 def wr(x,v,n=8):m.mem_write(x,int(v).to_bytes(n,'little'))
 def rd(x,n=8):return int.from_bytes(m.mem_read(x,n),'little')
 def arg(i):return m.reg_read(X+i)
 def run(start,*args,end=None,regs={}):
  m.reg_write(SP,stack);m.reg_write(LR,0x1ff000)
  for i in range(29):m.reg_write(X+i,regs.get(i,args[i] if i<len(args) else 0))
  stop=0x1ff000 if end==None else B+end
  try:m.emu_start(B+start,stop,count=3000000)
  except Exception:print('fault',hex(m.reg_read(PC)),hex(m.reg_read(LR)),events[-10:]);raise
  assert m.reg_read(PC)==stop,hex(m.reg_read(PC))
  print(case,hex(base),hex(start),hex(end) if end else 'LR','slice' if end else 'return',sep='\t',file=journal)
  return arg(0)
 stack=0x2ff000;funcs=0x130000;adapter=0x150000;ops=0x151000;ctx=0x110000;req=0x160000
 wr(B+0x3332d8,funcs);wr(adapter+8,ops);wr(B+0x2bc050,0,4)
 binds={funcs+94*8:'create',funcs+385*8:'get',funcs+192*8:'meta',B+0x28a488:'cfg',ops+272:'bounded',ops+24:'free',B+0x28a388:'contig',B+0x28a378:'pa',B+0x28a380:'freepa',funcs+0x610:'getmeta',funcs+0x680:'del',B+0x28a430:'pool',B+0x28a428:'poolfree',B+0x28a448:'mdl',B+0x28a450:'build',B+0x28a440:'freemdl'}
 binds.update({B+0x28a2a8:'mapmdl',B+0x28a2b0:'unmapmdl',B+0x28a310:'file',B+0x28a268:'close',B+0x28a008:'stall',B+0x28a080:'sleep',B+0x28a130:'tick',B+0x28a468:'dequeue',B+0x28a470:'enqueue',funcs+0x650:'context',B+0x28a350:'flush',B+0x3a03f0:'caps'})
 for j in [0x9e0,0x9e8,0x9c8,0x9d0]:binds[funcs+j]='lock'
 binds.update({B+0x28a460:'unlock',B+0x28a170:'string',B+0x28a3c0:'routine'})
 dynamic=[]
 model=MockS1()
 events=[];nodes=[];live={};allocs=[];pool=[];mdls=[];allocated_mdls=set();stores=[];hits=set()
 current=adapter;free_adapters=[]
 def newpool():
  pool.append(0x400000+len(pool)*(0x100 if case=='rxpool' else 0x10000));return pool[-1]
 def allocate(n):
  assert 0<n<=0x800000
  off=sum((t[1]+4095)&~4095 for t in allocs)
  va=0x800000+off;logical=base+off
  pa=logical if case in ('physical','tx-pa','pa-metafail') else (0xfffffc000 if case=='tx-top' else 0x123456000)+off
  assert pa+n<=1<<36 and va+n<=0x3000000
  if case not in ('physical','tx-pa','pa-metafail') and base<1<<36:model.map(logical,pa,n)
  allocs.append((va,n,logical,pa));live[va]=(n,logical)
  if case!='rxpool':print(' alloc VA/len/addr/backing',*[hex(i) for i in allocs[-1]])
  return va,logical
 def call(mu,pc,n,name):
  v=0
  if name=='cfg':v=arg(0)
  elif name not in ('log','lock','stall'):events.append((name,hex(m.reg_read(LR)-B-4)))
  if name=='string':
   ln=0
   while rd(arg(1)+ln,2):ln+=2
   wr(arg(0),ln,2);wr(arg(0)+2,ln+2,2);wr(arg(0)+8,arg(1))
  if name=='routine':
   dynamic.append(bytes(m.mem_read(rd(arg(0)+8),rd(arg(0),2))).decode('utf-16le'))
  if name=='unlock':
   assert arg(0) in allocated_mdls and rd(arg(0)+10,2)&2
   wr(arg(0)+10,0,2)
  if name=='tick':v=10000
  if name=='sleep' and case=='reset':wr(bar+56,0,4)
  if name=='caps':
   a,b=arg(2),arg(3)
   assert rd(a,4)==rd(b,4)==56 and rd(a+4,4)==0 and rd(a+48)==0
   assert rd(b+4,4)==rd(b+8,4)==1 and rd(b+32)==B+0x10db80
   print(' NetCx TX Mapping=None, RX allocation=driver attachment=driver return',hex(rd(b+32)-B))
  if name=='dequeue':v=rx+0x160
  if name=='context':v=out
  if name=='enqueue':
   assert arg(0)==rc+0x28 and arg(1)==rx+0x160 and arg(2)==rc+0x20 and len(live)==1
   assert model.walk(rd(rx+32))==allocs[0][3]
  if name=='create':wr(arg(4),0x141100)
  if name=='get':v=current
  if name=='bounded':
   assert (arg(0),rd(arg(1)),arg(2))==(adapter,0x2000000,0)
   nodes.append(arg(6))
   if case=='ctrlfail' and len(allocs)==3:pass
   elif case not in ('retry','oom') or case=='retry' and arg(6)==2:
    v,a=allocate(arg(3));wr(arg(7),a)
  if name=='meta':
   if case in ('metafail','pa-metafail'):v=0xc000009a
   else:
    h=newpool();wr(arg(5),h);wr(arg(6),h+32)
  if name=='getmeta':v=arg(1)+32
  if name=='free':
   free_adapters.append(arg(0))
   assert arg(0)==(adapter+0x500 if case=='rebind-live' else adapter) and live.pop(arg(3))==(arg(1),arg(2))
   if base<1<<36:model.release(arg(2),arg(1))
   if case!='rxpool':print(' free',hex(arg(2)),hex(arg(1)))
  if name=='contig':
   assert arg(2)==0xffffffff
   v,_=allocate(arg(0))
  if name=='pa':v=live[arg(0)][1]
  if name=='freepa':assert live.pop(arg(0))[0]==arg(1)
  if name in ('pool','new','new2'):v=newpool()
  if name=='zero':
   v=arg(0);m.mem_write(v,bytes([arg(1)&255])*arg(2))
  if name=='copy':
   assert arg(1)>=arg(3)
   m.mem_write(arg(0),bytes(m.mem_read(arg(2),arg(3))))
  if name=='mapmdl':
   assert arg(0)==mdls[0][0];v=0x690000
  if name=='unmapmdl':assert arg(0)==0x690000 and arg(1)==mdls[0][0]
  if name=='file':assert arg(5)==0x800000+0xf000 and arg(6)==4096
  if name=='mdl' and case!='mdl-fail':
   v=newpool();allocated_mdls.add(v);mdls.append((v,arg(0),arg(1)))
  if name=='build':
   assert arg(0)==mdls[-1][0]
   if case=='locked':wr(arg(0)+10,2,2) # force cleanup branch; not default nonpaged MDL state
  if name=='freemdl':assert arg(0) in allocated_mdls;allocated_mdls.remove(arg(0))
  m.reg_write(X,v);m.reg_write(PC,m.reg_read(LR))
 for i,(loc,fn) in enumerate(binds.items()):
  addr=0x180000+16*i;wr(loc,addr)
  m.hook_add(uc.UC_HOOK_CODE,call,fn,begin=addr,end=addr)
 for a,n in {0x9a98:'log',0x7fe8:'new',0x8200:'drop',0x9e70:'new2',0x9e18:'drop2',0x1000:'zero',0x124b24:'copy',0x1f0cc0:'post-reset-state',0x1ef3f0:'post-reset-service',0x32200:'notify'}.items():
  m.hook_add(uc.UC_HOOK_CODE,call,n,begin=B+a,end=B+a)
 executed=set()
 destinations={0x180000+16*i:name for i,name in enumerate(binds.values())}
 transfers={}
 def inst(m,pc,n,_):
  a=pc-B
  executed.add(a)
  op=struct.unpack_from('<I',buf,a)[0]
  if op&0xfffffc1f in (0xd61f0000,0xd63f0000):
   reg=(op>>5)&31
   assert reg<=28
   to=arg(reg);dest=destinations.get(to,hex(to-B) if B<=to<B+len(buf) else 'external')
   k=(hex(a),dest);transfers[k]=transfers.get(k,0)+1
 def record():
  for k,total in sorted(transfers.items()):print(case,hex(base),*k,total,sep='\t',file=traces)
 m.hook_add(uc.UC_HOOK_CODE,inst,begin=B,end=B+len(buf)-1)
 def track(m,pc,n,_):hits.add(pc-B)
 m.hook_add(uc.UC_HOOK_BLOCK,track)
 def store(m,t,a,n,x,_):stores.append((hex(m.reg_read(PC)-B),hex(a),hex(x&((1<<(8*n))-1))))
 bar=0x270000
 m.hook_add(uc.UC_HOOK_MEM_WRITE,store,begin=bar,end=bar+0xff)
 assert run(0x34298,ctx)==0
 if case in ('physical','tx-pa','pa-metafail'):wr(B+0x2bca90,0,4)
 if case in ('retry','oom'):wr(B+0x30dd44,2,2)
 l=B+0x30da90;wr(l+0x30,1,1)
 for j in (8,24):wr(l+j,l+j);wr(l+j+8,l+j)
 rc=0x200000;out=0x210000;ring=0x220000;desc=0x230000;cookie=0x240000
 if case.startswith('rebind'):
  wr(req+8,0x4000,4)
  run(0x8d58,ctx,req,req+256,req+264,0,0)
  assert rd(req+264)==base and rd(B+0x30dd58)==adapter
  if case=='rebind-drained':run(0x8fc0,0,0,0,rd(req+256),base)
  # Counterfactual order test; simulate two enablers sharing the wrapper's ops.
  current=adapter+0x500;wr(current+8,ops)
  assert run(0x34298,ctx)==0 and rd(B+0x30dd58)==current
  if case=='rebind-live':run(0x8fc0,0,0,0,rd(req+256),base)
  assert free_adapters==[current if case=='rebind-live' else adapter]
  print(' order probe original',hex(adapter),'free context',hex(free_adapters[0]),'drained before reinit',case=='rebind-drained')
 elif case=='dynamic':
  run(0x14b090,end=0x14b0c0,regs={21:ctx})
  run(0x1e49c0,end=0x1e49ec)
  assert dynamic==['IoGetDriverDirectory','MmMapIoSpaceEx'];print(' dynamic',dynamic)
 elif case=='locked':
  rx=run(0x73c0,rc,2048,0,128)
  assert not run(0x77f8,ctx,rx,1) and rd(rx+0xc0)==base
  run(0x7970,ctx,rx,1)
  root=ctx+0x16000;wr(root+0x3c8,rc);wr(rc+0x70,rx);wr(rc+64,1,4)
  md=newpool();allocated_mdls.add(md);wr(md+10,2,2);wr(rx+0x68,md)
  run(0x148d00,ctx)
  assert sum(n=='unlock' for n,p in events)==3 and len(live)==1
  run(0x8fc0,0,0,0,rd(rx+16),base)
 elif case.startswith('config'):
  value=int(case[-1]);wide=int(case[-2])
  wr(ctx+0x5a0,0x500000);wr(rc+0x1031c,value,4);wr(rc+0x2e0,wide,4);wr(rc+0x4c,36,4)
  run(0x2e608,ctx,rc)
  assert rd(ctx+0xb4c,4)==36 and rd(rc+0x1031c,4)==rd(B+0x2bca90,4)==1 and rd(B+0x30dd40,4)==wide
  assert run(0x34298,ctx)==0 and rd(B+0x30dd58)==adapter
  assert sum(n=='create' for n,p in events)==2+wide
  print(' config width',rd(ctx+0xb4c,4),'wide',wide,'alloc',value,'->',rd(B+0x2bca90,4))
 elif case.startswith('reset'):
  wr(req+8,0x4000,4);run(0x8d58,ctx,req,req+256,req+264,0,0)
  wr(B+0x30dd68,ctx);wr(ctx+0x7628,bar);wr(ctx+0x7630,bar+0x4000);wr(ctx+0x408,2,4)
  if case=='reset-skip':wr(ctx+0x54,64,4)
  m.hook_add(uc.UC_HOOK_MEM_WRITE,store,begin=bar+256,end=bar+0x4fff)
  result=run(0x1e34f8,ctx,4)
  delays=sum(e[0]=='sleep' for e in events)
  print(' RESET command4',hex(result),'sleeps',delays,'writes',stores,'active mock allocations',len(live))
  assert result==0 and delays=={'reset':2,'reset-timeout':91,'reset-skip':0}[case] and len(live)==1
  assert (0x1f129c in hits or 0x1f1280 in hits)==(case=='reset-timeout')
  # test harness drain only, not a driver reset completion
  run(0x8fc0,0,0,0,rd(req+256),base)
 elif case=='txmdl':
  wr(rc,ctx);wr(ctx+0x1c4,8,4)
  assert run(0x11dfd8,ctx,8)==0 and run(0x11e0a8,rc)==0
  assert [(addr,n) for _,addr,n in mdls]==[(allocs[0][0]+i*1600,1600) for i in range(8)]
  run(0x11e400,rc)
  assert not rd(rc+0x320) and [a for a,b in events].count('freemdl')==8
  run(0x8c98,ctx,ctx+0x1d0,0)
 elif case in ('dprx','refill'):
  wr(ctx+24,rc);wr(rc+0x44,2048,4)
  rx=run(0x73c0,rc,2048,0,128)
  assert rx and rd(rx+32)==base
  wr(ring+16,desc);wr(ring+28,32,4);wr(ring+36,2,4);wr(req,cookie);wr(cookie+16,23,4);wr(stack+36,3,4)
  if case=='refill':
   wr(stack+32,cookie)
   run(0x1d7758,end=0x1d77e0,regs={23:ctx,27:0,24:desc})
  else:run(0x1d6dac,end=0x1d6e84,regs={24:ctx,27:0,20:ring,22:req})
  assert rd(cookie)==rx and rd(rx+0xc0)==base and rd(desc,5)==base and rd(desc+5,3)==(23<<3|(6 if case=='refill' else 3))
  if case=='dprx':assert rd(ring+0x60,4)==2
  print(' RX ring',hex(rd(desc)), 'cookie',hex(rd(cookie)), 'mdl',mdls)
  run(0x7970,ctx,rx,1);assert rd(rx+0xc0)==0 and len(live)==1
  wr(out,ctx)
  assert rd(rx+0x198,4)==1
  run(0x10db80,0x130f00,rx)
  assert rd(ctx+0x9274,4)==1 and rd(rx+0x198,4)==0 and len(live)==1
  assert sum(x=='enqueue' for x,y in events)==1
  print(' NetCx RX callback returned buffer to driver pool, still mapped',hex(rd(rx+32)))
  run(0x8fc0,0,0,0,rd(rx+16),base)
 elif case=='caps':
  run(0x340c8,ctx,rc)
  assert not run(0x10c1c0,rc,0xf0d)
  wr(rc,ctx);rbuf=run(0x10c1c0,rc,0x800)
  assert rbuf and rd(rbuf+0x28)==0x800 and not allocs
 elif case in ('dptx','tso','linked'):
  wr(req+8,0x4000,4);run(0x8d58,ctx,req,req+256,req+264,0,0)
  a=rd(req+264)
  wr(rc,1 if case=='tso' else 2,4);wr(rc+24,out);wr(rc+32,out-8)
  wr(out+(24 if case=='tso' else 8),3,2)
  for i in range(3):
   off=i*4096
   if case=='tso':wr(out+0x30+24*i,a+off);wr(out+32+24*i,128+i,2)
   else:wr(out+24+16*i,a+off);wr(out+30+16*i,128+i,2)
  wr(req+8,4096,4)
  run(0x8d58,ctx,req,req+280,req+288,0,0)
  ext=rd(req+288);extva=rd(req+280)
  assert ext!=a and model.walk(ext)==allocs[1][3]
  wr(ring+8,extva)
  wr(ctx+8,0x570000);wr(0x570010,0x580000);wr(0x580468,1,2);wr(0x5804c8,ring)
  if case=='dptx':
   seg=0x540000;wr(seg+0x120,3,4);wr(seg+0x170,ctx);wr(seg+56,128)
   for i in range(3):
    wr(seg+0xc0+8*i,a+4096*i);wr(seg+0xf0+8*i,128+i)
   m.mem_write(out,bytes(160));assert run(0x1b4b30,ctx,seg,out,rc)==seg
  if case=='linked':
   seg=0x540000
   m.mem_write(out,bytes(160))
   for i in range(3):
    wbuf=seg+i*0x400;private=0x600000+i*0x1000
    wr(private+0x1f8,rd(req+256)+4096*i);wr(private+0x208,a+4096*i)
    run(0x3f660,wbuf,1,128+i,private)
    wr(wbuf+24,rd(wbuf+16));wr(wbuf+56,128+i)
    if i<2:wr(wbuf+0x178,wbuf+0x400)
   assert run(0x1b48b8,ctx,seg,out,rc)==seg and rd(rc,4)==5 and rd(out+8,2)==3
   assert [rd(out+24+16*i,6) for i in range(3)]==[a+4096*i for i in range(3)]
   print(' linked TX -> callbacks -> 3 DMA addresses')
  assert run(0x1b4530,ctx,rc,0)==ring
  assert [rd(extva+24+8*i) for i in range(3)]==[a+i*4096|((128+i)<<48) for i in range(3)]
  print(' TX fragments',*[hex(rd(extva+24+i*8)) for i in range(3)])
  # Supply an extension descriptor pointer and the original driver HAL table.
  chip=0x580000;dev=0x590000;entry=0x5a0000
  run(0x1dda88,chip);assert rd(rd(chip+0x61b8)+0x50)==B+0x1db950
  wr(ctx+0x58,chip);wr(ctx+0x20,chip);wr(dev+8,chip);wr(entry+16,ring);wr(ring+16,ext)
  wr(entry+42,4,2);wr(entry+24,2,4)
  wr(ring+16+0x100,desc+0x1000);wr(ring+28+0x100,32,4);wr(ring+36+0x100,8,4)
  m.mem_write(stack,bytes(160))
  ts=rd(B+0x1b40f0);m.mem_map(ts&~4095,4096);wr(ts,111)
  wr(ctx+44*40,ring+0x100)
  assert run(0x1b3c30,ctx,dev,entry,0,0,0,0)==0
  assert rd(desc+0x1004,5)==ext and rd(entry+42,2)&32
  print(' TCL ring addr',hex(rd(desc+0x1004,5)))
  assert all(model.walk(rd(extva+24+i*8,5))==allocs[0][3]+4096*i for i in range(3))
  if case=='linked':
   for i in range(3):run(0x7968,ctx,seg+i*0x400,0)
   assert len(live)==2
   run(0x8fc0,0,0,0,extva,ext);run(0x8fc0,0,0,0,rd(req+256),a)
   model.verify();assert not live and rd(l+24)==l+24 and rd(l+32)==l+24
   print(' exact',','.join('%x'%x for x in sorted(executed)))
   record();print('PASS',case,hex(base));return
  # Completion slice with synthetic hardware cookie (pool 0, slot 2).
  wr(ctx+0x440,req);wr(req,cookie);wr(ctx+0x410,128,2);wr(desc+4,2<<11,4)
  wr(cookie+256+42,0x21,2);wr(stack+8,0)
  run(0x1b2914,end=0x1b2aa4,regs={20:desc,19:ctx,23:0,14:B+0x2cd000})
  assert m.reg_read(X+26)==cookie+256 and m.mem_read(cookie+256+44,32)==m.mem_read(desc,32)
  # Independent HTT status type 4, same cookie and same extension pointer.
  wr(req,entry-256);wr(entry+32,dev);wr(dev+16,chip);wr(dev+0x2c70,1,4)
  wr(chip+0x414,1,4);wr(chip+0x58,chip);wr(entry+8,seg if case=='dptx' else 0x540000)
  wr(0x540000+0x48,1<<19,4);wr(0x540000+0x170,ctx);wr(0x540000+16,rd(req+256));wr(0x540000+40,128,4)
  wr(desc+8,4<<9,4);wr(entry+52,1,4)
  run(0x1b2914,end=0x1b2aa4,regs={20:desc,19:ctx,23:3,14:B+0x2cd000})
  assert rd(chip+0x418)==entry and rd(chip+0x4c8)==ring and rd(entry+42,2)==0 and len(live)==2
  print(' HTT returned entry and extension; buffers still live',len(live))
  run(0x8fc0,0,0,0,extva,ext)
  run(0x8fc0,0,0,0,rd(req+256),base)
 elif case in ('mhifresh','mhipool'):
  # MHI after queue reservation, before its runtime branch. Fabricate the host object links only.
  wr(stack+0x20,desc);wr(desc+40,1024);wr(ctx+8,rc);wr(ctx,rc)
  wr(rc+8,rc);wr(rc+24,rc);wr(rc+16,rc);wr(rc+0xd0,rc)
  wr(rc+0x163c8,rc);wr(rc+0x16c8,rc);wr(rc+0x40,ring)
  if case=='mhipool':
   wr(req+8,0x4000,4);run(0x8d58,ctx,req,req+256,req+264,0,0)
   wr(ctx+0x7c64,1,4);wr(ring,ring+256);wr(ring+256,ring)
   wr(ring+256+0x1c,1,2);wr(ring+256+32,0x4000);wr(ring+256+0x78,cookie)
   wr(cookie+16,rd(req+256));wr(cookie+24,rd(req+264))
  run(0x1e4bdc,end=0x1e4d40,regs={19:0x7c64,21:ctx,22:0x680000,23:1,25:rc,26:out})
  assert rd(out)==desc and rd(desc)==rd(desc+16)==base and rd(desc+24)==allocs[0][0]
  run(0x1e4e60,ctx,desc)
  assert not rd(desc+8) and not rd(desc+0x3c,4)
  print(' MHI returned',hex(base),'remaining mappings',len(live))
  if case=='mhipool':
   assert len(live)==1 and rd(ring+256+0x78)==cookie and rd(ring+256+0x1c,2)==1
   run(0x8fc0,0,0,0,rd(req+256),base)
 elif case=='tre':
  wr(req+4,256,4);wr(req+16,ctx);wr(ctx+0x438,rc)
  assert run(0x1f5d30,req)==0
  sw=ctx+0x2b50
  assert [rd(rc+i) for i in [12,20,28,36]]==[base,4096,base,base] and rd(sw)==allocs[0][0]
  print(' TRE hw base/len/rp/wp',*[hex(rd(rc+i)) for i in (12,20,28,36)])
  # Reuse the same test data in an event context. Different index arrays in the real device.
  wr(ctx+0x430,rc);wr(ctx+0x51f0,sw);wr(rc+28,base+16);wr(rc+36,base+32)
  run(0x1f3438,ctx,0)
  assert rd(rc+28)==rd(rc+36)==base and rd(sw+8)==rd(sw)
  wr(rc+28,base+16);wr(rc+36,base+48)
  run(0x1f5510,ctx,0)
  assert rd(rc+28)==rd(rc+36)==base
  assert run(0x1f5488,ctx,rc,sw)==0 and not rd(rc+12) and not rd(sw)
 elif case.startswith('bhi'):
  wr(ctx,rc);wr(ctx+0xa8,0x100000);wr(ctx+0xe8,4096,4);wr(ctx+0xb8,0x20000);wr(ctx+0xa0,0x10000)
  assert run(0x1e78b8,ctx)==0
  e=rd(ctx+0xc0);assert rd(e+0x20)==rd(e+0x28)==base
  run(0x1e83e8,end=0x1e846c,regs={21:ctx,23:ctx+0xc0,24:0x20000,25:48,26:0,27:0x300000})
  assert rd(ctx+0xf0)==rd(rd(ctx+0xc8))==base
  wr(ctx+0x7630,bar);wr(B+0x30dd68,ctx)
  ts=rd(B+0x1e8a80);m.mem_map(ts&~4095,4096);wr(ts,0x111)
  wr(ctx+0x408,2,4)
  def response(m,t,a,n,x,_):wr(bar+44,(2 if case=='bhi' else 3)<<30,4)
  m.hook_add(uc.UC_HOOK_MEM_READ,response,begin=bar+44,end=bar+47)
  result=run(0x1e8800,ctx)
  print(' FW result',hex(result))
  assert result==(0 if case=='bhi' else 0xffffff92)
  assert rd(bar+8)==base and rd(bar+16,4)==0x10000 and rd(bar+24,4)==0x111
  print(' BHI BAR',stores)
  run(0x1e8038,ctx+0xc0);assert not rd(ctx+0xc0)
 elif case in ('returnrx','rxcleanup'):
  rx=run(0x73c0,rc,2048,0,128)
  assert rd(rx+0x40)==base and rd(rx+0x198,4)==1
  if case=='returnrx':run(0x75b0,rx)
  else:run(0x755c,end=0x757c,regs={21:rx})
 elif case=='segpartial':
  wr(req+8,4096,4);run(0x8d58,ctx,req,req+256,req+264,0,0)
  wr(out+24,desc);wr(desc,rd(req+256));wr(desc+8,rd(desc)+4096);wr(desc+16,base)
  run(0x8c50,end=0x8c80,regs={19:out,20:1})
 elif case=='mdl-cleanup':
  m.reg_write(FP,0x2ff200);wr(0x2ff218,4096,4)
  run(0xf3fd8,end=0xf40ec,regs={19:4096,22:ctx,21:req,23:1,24:out})
  run(0xf420c,end=0xf4234)
 elif case.startswith('mdl-'):
  m.reg_write(FP,0x2ff200);wr(0x2ff218,4096,4)
  run(0xf3fd8,end=0xf40ac if case=='mdl-fail' else 0xf41e8,regs={19:4096,22:ctx,21:req,23:1,24:out})
  if case!='mdl-fail':
   assert rd(out+4)==0x690000 and rd(out+12)==base and rd(req+16)==base
   print(' mapped MDL alias and logical address',hex(rd(out+4)),hex(rd(out+12)))
   if case=='mdl-one':run(0xf3e80,end=0xf3ef4,regs={27:req,11:0,12:40})
   elif case=='mdl-all':run(0xf3da0,end=0xf3ddc,regs={19:req+16,22:B+0x28a000,23:B+0x28a000})
   else:run(0xf18a0,end=0xf18e0,regs={19:req+16})
 elif case in ('align1','align2','file','alldrop','itemdrop'):
  wr(ctx+48,rc);wr(rc+16,ctx);wr(out+8,4096,4)
  if case=='file':
   wr(stack+0xc0,4096,4);wr(stack+32,0x881)
   run(0x116ff4,end=0x117154,regs={20:ctx})
   assert rd(ctx+0xcf8)==base+0xf000 and rd(ctx+0xd10)==base
   run(0x1156e8,end=0x115710,regs={19:ctx})
  elif case in ('align1','alldrop'):
   run(0x117ae0,end=0x117be4,regs={19:req,20:ctx,24:out})
   assert rd(req+24)==base and rd(req+40)==base+0xf000 and rd(req+32)==0x80f000
   if case=='align1':run(0x117b18,end=0x117b2c,regs={19:req,4:base,10:0x11000})
   else:run(0x1147b0,end=0x1147e4,regs={19:req+16})
  else:
   run(0x117f4c,end=0x118070,regs={20:ctx,21:0,26:out})
   assert rd(ctx+0xd88)==base and rd(ctx+0xd98)==base+0xf000 and rd(ctx+0xd90)==0x80f000
   if case=='align2':run(0x117f90,end=0x117fa8,regs={20:ctx,21:0,4:base,10:0x11000})
   else:run(0x1183d0,end=0x1183e8,regs={19:ctx+0xda4})
  print(' 64K aligned logical',hex(base+0xf000),'original freed',hex(base))
 elif case in ('rxpool','rxpartial'):
  root=ctx+0x16000;wr(root+0x3c8,rc);wr(rc+0x70,0x2100000)
  n=356 if case=='rxpool' else 1
  for i in range(n*32):wr(0x2100000+480*i+40,2048)
  wr(rc+64,n*32,4);wr(ctx,ctx)
  run(0x14ac44,end=0x14ade4 if n>1 else 0x14ad4c,regs={20:root,21:ctx,22:ctx})
  assert len(live)==n
  for i in range(n*32):
   slot=0x2100000+480*i
   assert rd(slot+16)==0x800000+i*2048 and rd(slot+32)==base+i*2048
   assert model.walk(rd(slot+32))==0x123456000+i*2048
  if n>1:
   assert len(allocated_mdls)==n*32
   run(0x148d00,ctx);assert not allocated_mdls and len(live)==n
   run(0x1493f8,end=0x14943c,regs={19:root})
  else:run(0x14b210,end=0x14b238,regs={23:root,20:0xb98})
  print(' RX pool arrays',n,'slots',n*32,'MDLs',len(mdls),'still live',len(live))
 elif case=='wrapper':
  wr(ctx,rc);wr(B+0x30da80,36 if base>>32 else 32,4)
  va=run(0x88b0,ctx,16384,req)
  assert va and rd(req)==base
  run(0x8948,ctx,16384,va,base)
 elif case in ('ctrl','ctrlfail'):
  wr(ctx+0x7658,4,4);wr(ctx+0x75c0,req);wr(ctx+0x51f0,ring)
  for i in range(4):wr(req+40*i,256+i,4)
  ret=run(0x1e5ce0,ctx)
  print(' MHI event/control',hex(ret),len(allocs),'live',len(live))
  if case=='ctrlfail':
   assert (ret&0xffffffff)==0xfffffff4 and len(allocs)==3 and not rd(ctx+0x418)
  else:
   assert ret==0 and len(live)==5
   for pair,offset in [((0x438,0x450),0),((0x440,0x458),0x11b4),((0x430,0x448),0x11e0)]:
    assert rd(ctx+pair[0])==allocs[0][0]+offset and rd(ctx+pair[1])==base+offset
   for i in range(4):
    va,n,la,pa=allocs[i+1]
    assert rd(ring+96*i)==va and [rd(rd(ctx+0x430)+44*i+x) for x in (12,20,28,36)]==[la,n,la,la]
   run(0x1e5118,end=0x1e519c,regs={21:ctx,23:0x7658,27:0x60})
 elif case in ('tx','tx-top','tx-pa'):
  assert not run(0x11e208,ctx,8)
  for i in range(8):
   assert run(0x8818,ctx+0x258,i,out,out+8,out+16)==0
   assert rd(out)==allocs[0][0]+2048*i and rd(out+8)==base+2048*i
  print(' TX[7]',hex(rd(out)),hex(rd(out+8)))
  assert run(0x11e1a8,ctx,7,rc)==0 and rd(rc+0x208)==base+7*2048
  run(0x3f660,out,1,512,rc)
  wr(out+24,rd(out+16)+128);wr(out+56,512)
  assert not run(0x77f8,ctx,out,0)
  assert rd(out+0xc0)==base+7*2048+128
  print(" TX direct value from type-1 callback",hex(rd(out+0xc0)))
  # Feed the actual type-1 callback address to both driver descriptor builders.
  pkt=0x590000;params=0x5a0000;sg=0x5b0000;counter=0x5c0000
  assert run(0x1b4b30,ctx,out,sg,params)==out
  a=base+7*2048+128
  assert rd(sg+8,2)==1 and rd(sg+0x18,6)==a and rd(sg+0x1e,2)==512
  wr(out+0x240,pkt);wr(out+0x224,60,4);wr(out+0x228,14,2)
  wr(params+8,sg);wr(params+24,counter)
  assert run(0x1e1468,ctx,out,params)==1
  assert rd(sg+0x38)==a and rd(sg+0x28,2)==512 and rd(counter+8,4)==1
  if case=='tx-pa':
   assert 'bounded' not in [n for n,k in events] and model.walk(a) is None and a==0x85003880
   print(' counterfactual PA to fragment without adapter',hex(a))
  else:
   assert model.walk(a)==allocs[0][3]+7*2048+128
   if case=='tx-top':
    assert model.walk(base+0x3fff)==(1<<36)-1 and model.walk(base+0x4000)==model.walk(base-1)==None
    print(' high PA end inclusive',hex(model.walk(base+0x3fff)))
  run(0x1b6d78,ctx,sg,counter)
  assert not rd(counter+8,4) and len(live)==1 and rd(sg+0x38)==a
  print(' TX callback -> SG and TSO',hex(a),'TSO count now 0, first fragment field unchanged, buffer live')
  run(0x7970,ctx,out,0);assert rd(out+0xc0)==0 and len(live)==1
  run(0x8c98,ctx,ctx+0x258,0)
 else:
  wr(req+8,0x4000,4)
  run(0x8d58,ctx,req,req+256,req+264,0,0)
  if case in ('retry','oom'):assert nodes==[0,1,2] and not any(z[0]=='contig' for z in events)
  if case not in ('metafail','oom','pa-metafail'):
   va=rd(req+256);a=rd(req+264)
   assert rd(rd(l+24)+0x38)==a==base and rd(rd(rd(l+24)+16)+40)==a
   if case=='ce':
    wr(ring+0x40,desc+256);wr(ring+0x28,desc);wr(ring+0x50,cookie)
    for j in (0x10,0x18,0x1c):wr(stack+j,0,4)
    wr(stack+0x30,a)
    run(0x1a8360,end=0x1a8414,regs={22:ring,21:ctx,24:0,25:va,26:7})
    lo=a&0xffffffff;mask=(1<<36)-1
    assert rd(desc)&mask==a&mask and rd(cookie)==va
    for i in (24,32,40,160):wr(stack+i,out+i)
    wr(stack+20,7,4)
    run(0x1a8d8c,end=0x1a8dfc,regs={19:desc+256,20:desc,21:0,22:ring,23:out,26:0})
    assert rd(out+24)==lo and rd(out)==va and rd(cookie)==0
    print(' CE TX desc36 / returned address / cookie',hex(rd(desc)&mask),hex(rd(out+24)),hex(rd(out)))
    run(0x1a87f0,end=0x1a8834,regs={20:ring,23:0,24:va,25:a})
    assert rd(desc)&mask==a&mask and rd(cookie)==va
    for i in (16,24,32):wr(stack+i,out+i)
    run(0x1a8aac,end=0x1a8b1c,regs={19:ring,20:0,21:out,22:desc,24:0,25:7,26:1024,27:out+40})
    assert rd(out+40)==lo and rd(out)==va and not rd(cookie)
    print(' CE RX desc36 / returned address / cookie',hex(rd(desc)&mask),hex(rd(out+40)),hex(rd(out)))
   if case=='sweep':run(0x7c30)
   else:run(0x8fc0,0,0,0,va,a)
  else:assert not rd(req+256) and not rd(req+264)
 assert not live and rd(l+24)==l+24 and rd(l+32)==l+24
 print(' events',events if case!='rxpool' else sorted(set(events)),'nodes',sorted(set(nodes)) if case=='rxpool' else nodes)
 assert not allocated_mdls
 print(' exact',','.join('%x'%x for x in sorted(executed)))
 print(' blocks',','.join('%x'%h for h in sorted(hits) if 0<=h<len(buf)))
 model.verify()
 record();print('PASS',case,hex(base))
for k in ('locked','dynamic','pa-metafail'):test(k,0x85000000)
for base in [0x41000000,0xa41000000]:
 for name in ['linked','wrapper','mhifresh','mhipool','ctrl','ctrlfail','refill','common','tre','tx','bhi','ce','txmdl','dprx','dptx','tso']:test(name,base)
for name in ('retry','oom','metafail','physical'):test(name,0x85000000)
test('ce',0x1041000000)
for name in ('sweep','caps','config00','config01','config10','config11','bhi-fail','reset','reset-timeout','reset-skip'):test(name,0x41000000)

test('tx-pa',0x85000000)
test('tx-top',0xffffc000)

for case in ('mdl-fail','mdl-one','mdl-all','mdl-stop','file','align1','align2','rxpartial','rxpool'):test(case,0x41001000)

for name in ('returnrx','rxcleanup','segpartial','mdl-cleanup','alldrop','itemdrop'):test(name,0x41001000)

for case in ('rebind-live','rebind-drained'):test(case,0x41000000)
