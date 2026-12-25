"""Abstract page-granular translation oracle only. No OS or SMMU calls."""
class MockS1:
 def __init__(self): self.leaves={};self.cache={};self.pending=set();self.checked=0
 def map(self,a,pa,n):
  assert not (a|pa)&4095 and 0<n and a+n<=1<<36 and 1<<32<=pa<pa+n<=1<<36
  for j in range(0,n,4096):
   key=a+j
   assert key not in self.pending and self.walk(key) is None
   self.leaves[key]=pa+j
   assert self.walk(key)==pa+j and self.walk(key+4095)==pa+j+4095
   self.checked+=1
 def walk(self,a):
  k=a&~4095
  if k not in self.cache:
   if k not in self.leaves:return None
   self.cache[k]=self.leaves[k]
  return self.cache[k]+(a&4095)
 def release(self,a,n):
  for j in range(0,n,4096):
   k=a+j;old=self.leaves.pop(k);self.pending.add(k)
   assert self.walk(k)==old # stale until modeled sync
  for k in self.pending:
   self.cache.pop(k)
   assert self.walk(k) is None
  self.pending.clear()
 def verify(self):
  assert not (self.leaves or self.pending or self.cache)
  print(' model page checks',self.checked)
