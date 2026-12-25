"""Per-instruction independent routing model. All offsets relative to 0x15000000."""
from pathlib import Path
import csv
from collections import Counter
ids=(0xe0,0x2800,0x2802,0x2c00,0x2c02,0x1c00,0x1c01)
class Audit:
 def __init__(self,mode,reg,active):
  self.orig=reg.copy();self.r=reg;self.n=0;self.ph=Counter();self.initial=self.check()
  assert self.initial==['0:T74']+['3:T3']*4+['deny','4:T5'],self.initial
  self.prev=self.initial;self.count=Counter();self.trace=open('logs/'+mode+'.tsv','w')
  self.out=csv.writer(self.trace,delimiter='\t',lineterminator='\n')
  self.out.writerow(['index0','step','n0','pcRVA','function','offset','bytes','old','new']+[hex(i) for i in ids])
 def check(self):
  r=self.r; result=[]
  slots=[(i,r[0x800+4*i]) for i in range(113) if r[0x800+4*i]>>31]
  for sid in ids:
   matches=[i for i,x in slots if not (sid^x)&0x7fff&~(x>>16)]
   if r[0]&1:res='clientPD'
   elif not matches:res='deny' if r[0]&1024 else 'OPEN'
   elif len(matches)>1:res='CONFLICT'
   else:
    i=matches[0];s=r[0xc00+4*i];t=s>>16&3;c=s&255
    if t:res=['','OPEN','deny','undefined'][t]
    else:
     res='%d:T%d'%(i,c)
     cb=0x80000+4096*c
     fields=[0x1000+c*4,0x1800+c*4,0x800+i*4,0xc00+i*4]+[cb+k for k in (0,4,16,32,36,40,44,48,56,60)]
     if any(r.get(k)!=self.orig.get(k) for k in fields):res+='*'
   result.append(res)
  return result
 def record(self,step,pc,fn,x,n,val):
  assert x%4==0 and n in (4,8)
  old=sum(self.r.get(x+j,0)<<(j*8) for j in range(0,n,4))
  for j in range(0,n,4):self.r[x+j]=(val>>(j*8))&0xffffffff
  state=self.check()
  self.out.writerow([self.n,step,self.ph[step],hex(pc),fn,hex(x),n,hex(old),hex(val&((1<<(n*8))-1))]+state)
  if self.prev!=state: print('transition',self.n,step,self.ph[step],fn,hex(x),hex(val),*state)
  for i,(now,target) in enumerate(zip(state,self.initial)):
   if now!=target and not (i==6 and now=='deny'):self.count[hex(ids[i])]+=1
  self.prev=state;self.n+=1;self.ph[step]+=1
 def close(self):
  self.trace.close()
  print('post-store snapshots',self.n,'deviations (changed domain requires independent proof)',dict(self.count))
