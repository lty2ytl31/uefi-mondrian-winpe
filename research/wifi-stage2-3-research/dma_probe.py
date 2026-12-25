"""Offline call-boundary replay from the original read-only Qualcomm PE. No host device."""
from driver import *
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_SP as SP,UC_ARM64_REG_LR as LR,UC_ARM64_REG_PC as PC
def test(enable,case):
 m=uc.Uc(uc.UC_ARCH_ARM64,uc.UC_MODE_ARM)
 m.mem_map(B,(len(buf)+4095)&~4095);m.mem_write(B,buf)
 m.mem_map(0x100000,0x200000)
 def wr(x,v,n=8):m.mem_write(x,int(v).to_bytes(n,'little'))
 def rd(x,n=8):return int.from_bytes(m.mem_read(x,n),'little')
 def arg(i):return m.reg_read(X+i)
 def run(rva,*args):
  m.reg_write(SP,0x2ff000);m.reg_write(LR,0x1ff000)
  for j,k in enumerate(args):m.reg_write(X+j,k)
  try:m.emu_start(B+rva,0x1ff000,count=30000)
  except Exception:print(case,hex(m.reg_read(PC)),hex(m.reg_read(LR)),calls,cfg);raise
  assert m.reg_read(PC)==0x1ff000
  return arg(0)
 funcs=0x130000;adapter=0x150000;ops=0x151000;ctx=0x110000;req=0x160000;mem=0x170000
 wr(B+0x3332d8,funcs);wr(adapter+8,ops)
 binds={funcs+94*8:'create',funcs+385*8:'get',funcs+192*8:'meta',B+0x28a488:'cfg',ops+272:'bounded',ops+24:'free',B+0x28a388:'contig',B+0x28a378:'pa',B+0x28a380:'freepa'}
 calls=[];cfg=[];iova=0x41000000;pa=0x85000000
 def call(mu,pc,n,name):
  v=0
  if name=='cfg':v=arg(0)
  else:calls.append(name)
  if name=='create':
   q=arg(2)
   if enable and case=="normal":Path("logs/profile%d.bin"%rd(q+4,4)).write_bytes(m.mem_read(q,80))
   cfg.append((rd(q,4),rd(q+4,4),rd(q+8),rd(q+64,4),rd(q+68,4),rd(q+72,4)))
   if case=='fail-first' or case=='fail-second' and len(cfg)==2:v=0xc0000001
   else:wr(arg(4),0x141000+len(cfg)*0x100)
  if name=='get':
   assert arg(1)==0x141100 and arg(2)==1
   if case!='missing':v=adapter
  if name=='bounded':
   assert (arg(0),rd(arg(1)),arg(2),arg(3),arg(4))==(adapter,0x2000000,0,0x4000,0)
   if case!='oom':wr(arg(7),iova);v=mem
  if name=='meta':
   if case=='fail-meta':v=0xc000009a
   else:wr(arg(5),0x173000);wr(arg(6),0x175000)
  if name=='free':assert (arg(0),arg(1),arg(2),arg(3))==(adapter,0x4000,iova,mem)
  if name=='contig':
   assert arg(2)==0xffffffff
   v=mem
  if name=='pa':assert arg(0)==mem;v=pa
  m.reg_write(X,v);m.reg_write(PC,m.reg_read(LR))
 for i,(loc,fn) in enumerate(binds.items()):
  addr=0x180000+16*i;wr(loc,addr)
  m.hook_add(uc.UC_HOOK_CODE,call,fn,begin=addr,end=addr)
 wr(B+0x2bc050,0,4) # suppress driver trace sink in stand-alone simulation
 wr(B+0x30dd40,enable,4)
 status=run(0x34298,ctx)
 expected=[(80,2,8388608,0,3,2)]
 if enable and case not in ('fail-first','missing'):expected.append((80,4,8388608,36,3,2))
 assert cfg==expected
 print(enable,case,cfg,hex(status),end=' ')
 if case in ('fail-first','fail-second','missing'):
  assert status&0xffffffff==0xffffffff
 else:
  assert status==0 and rd(B+0x30dd58)==adapter
  assert rd(B+0x2bca90,4)==1
  if case=='physical':wr(B+0x2bca90,0,4)
  wr(req+8,0x4000,4)
  status=run(0x8440,req,req+256,req+264)
  result=rd(req+264);print(hex(result),end=' ')
  if case in ('fail-meta','oom'):
   assert not result and not status and not rd(req+256)
   assert ('free' in calls)==(case=='fail-meta')
   assert 'contig' not in calls
  else:
   assert status and rd(req+256)==mem and result==rd(0x175008)==(pa if case=='physical' else iova)
 print(calls)
for e in (0,1):
 for k in ('normal','physical','oom','fail-first','missing','fail-meta'):test(e,k)
test(1,'fail-second')
