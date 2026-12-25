from driver import *
from bisect import bisect_right
from collections import defaultdict
import sys
pdata=p.OPTIONAL_HEADER.DATA_DIRECTORY[3]
starts=[x[0] for x in struct.iter_unpack('<II',buf[pdata.VirtualAddress:pdata.VirtualAddress+pdata.Size])]
def fn(pc):return starts[bisect_right(starts,pc)-1]
def d(x,y=None):
 if not y:x=fn(x);y=starts[bisect_right(starts,x)]
 for l in dis(x,y).splitlines():
  if l.startswith('140'): print(l.split(' //')[0].split(' <')[0][3:].replace('     ','').replace('0x140','@').strip())
if __name__=='__main__':
 for z in sys.argv[1:]:
  if z.startswith('!'):
   name=z[1:]
   for m in re.finditer(re.escape(name.encode()),buf):
    a=m.start()
    print(name,hex(a),[(hex(fn(x)),hex(x)) for x,_ in refs(a)])
  else:d(*[int(x,16) for x in z.split('-')])
