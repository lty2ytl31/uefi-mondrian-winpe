import sys,os,struct,pefile
from pathlib import Path
v=Path(os.environ['v'])
sys.path.insert(0,str(Path(os.environ['src'])/'drivers/k60-ufs/tests'))
from miniport import Mini,m,P,BUF,PAGE,READ,WRITE,transfer
pe=pefile.PE(str(v/'driver/package/K60Ufs.sys'))
test=Path('scripts/test-win11-storage.py').read_text()
harness=test[:test.index("a=load('UfsPassThruDxe')")]+"""
version=2
view=rollback=0
limit=124132096
if True:
    if True:
"""+test[test.index("        a=load('MondrianUfsDxe')",test.index('for version,view,rollback')):test.index("        with path.open('rb') as disk:")]+"""
        status=call('CreateDisk',driver,scsi,scsi+0x100,0,view)
        assert (status==0)==expect and len(installed)==int(expect), (status,installed)
        if expect:
            media=int.from_bytes(a.read(installed[0]+8,8),'little')
            assert int.from_bytes(a.read(media+24,8),'little')==blocks-1
            assert a.read(media+7,1)==bytes([1])
            iface=installed[0]
            def request(off,start,n):
                a.uc.reg_write(LR,end)
                a.run(int.from_bytes(a.read(iface+off,8),'little'),end,iface,1,start,n*4096,0x340000)
                return a.arg(0)
            for x in (0,256,85760,blocks-257,blocks-1):
                assert request(24,x,1)==0 and disk.lba==3197696+x
                assert a.read(0x340000,4096)==disk.read(4096)
            for x,n in ((blocks,1),(blocks-1,2),(2**64-1,1)):
                assert request(24,x,n)==0x8000000000000002
            for x in (0,1,256,81664,85760,blocks-257,blocks-1,blocks,2**64-1):
                assert request(32,x,1)==0x8000000000000008
            print('PASS UEFI BlockIO 5 translated reads, 3 out-of-bounds reads rejected, 9 writes protected')
        else:assert status==0x8000000000000021
"""
class Virtual:
 def __init__(self):self.parts={}
 def put(self,l,data):
  assert len(data)%PAGE==0
  for i in range(0,len(data),PAGE):self.parts[l+i//PAGE]=bytes(data[i:i+PAGE])
 def seek(self,n):
  assert n%PAGE==0
  self.lba=n//PAGE
 def read(self,n):
  assert n%PAGE==0
  return b''.join(self.parts.get(self.lba+i,bytes(PAGE)) for i in range(n//PAGE))
def check(d,ok):
 a=Mini(pe,d);a.v2=True
 assert a.attach()==ok
 exec(harness,dict(disk=d,expect=ok,blocks=m.V2_DISK))
 return a
def io(a):
 n=m.V2_DISK
 assert a.io(bytes([37])+bytes(9),8,READ)==1 and bytes(a.u.mem_read(BUF,8))==P('>II',n-1,PAGE)
 assert a.io(bytes([158,16])+bytes(8)+P('>I',32)+bytes(2),32,READ)==1 and bytes(a.u.mem_read(BUF,12))==P('>QI',n-1,PAGE)
 for lo,hi in [(m.GAP,m.BOOT-m.GAP),(m.V2_START,m.V2_START+m.V2_COUNT)]:
  for start,c,ok in [(lo,1,True),(hi-1,1,True),(lo-1,2,False),(hi-1,2,False),(hi,1,False),(lo-1,1,False)]:
   before=len(a.req);buf=bytes([start%251+1])*PAGE
   a.u.mem_write(BUF,buf)
   assert (a.io(transfer(42,start,c),c*PAGE,WRITE)==1)==ok
   if ok:
    assert a.req[-1][1]==start+m.WINDOW and a.io(transfer(40,start,1),PAGE,READ)==1 and bytes(a.u.mem_read(BUF,PAGE))==buf
   else:assert len(a.req)==before
 for start in [0,1,2,n-5,n-1,n,5,m.BOOT-m.GAP,m.V2_START-1,2**64-1,m.LAST-m.WINDOW,m.LU-1]:
  before=len(a.req);assert a.io(transfer(138,start,1),PAGE,WRITE)!=1 and len(a.req)==before
 for start,c in [(n,1),(n-1,2),(2**64-1,1)]:
  before=len(a.req);assert a.io(transfer(136,start,c),PAGE,READ)!=1 and len(a.req)==before
 print('PASS capacities 10/16',n,'blocks; ESP+NTFS 4 readbacks, 20 write rejects, 3 read rejects')
def run():
 for count in [33554432,120848384,33554433,4613*262144//10,120928505,120848385,0xffffffff]:
  m.V2_COUNT=count;m.V2_DISK=m.V2_START+count+m.GAP
  d=Virtual()
  for k,b in m.outer().items():d.put(k,b)
  if count<0xffffffff:
   for k,b in m.system_tables().items():d.put(m.WINDOW+k,b)
   d.put(m.WINDOW-1,m.system_seal())
  else:
   m.V2_DISK=33554432+86016;d.put(m.WINDOW-1,m.system_seal())
  for fat in (True,False):
   h=bytearray(PAGE);h[11:14]=bytes([0,16,1]);h[510:512]=bytes([85,170])
   if fat:
    h[82:90]=b'FAT32   ';h[32:36]=P('<I',m.FAT_BLOCKS)
    d.put(m.WINDOW+m.GAP,h)
   else:
    h[3:11]=b'NTFS    ';h[40:48]=P('<Q',count-1);d.put(m.WINDOW+m.V2_START,h)
  ok=count in (33554432,120848384)
  a=check(d,ok); print('PASS signed + UEFI',count,ok)
  if not ok:continue
  io(a)
  for pos in [1,m.LU-1,m.WINDOW-1,m.WINDOW,m.WINDOW+1,m.WINDOW+2,m.WINDOW+m.V2_DISK-5,m.WINDOW+m.V2_DISK-1,m.WINDOW+m.GAP,m.WINDOW+m.V2_START]:
   data=d.parts[pos];bad=bytearray(data);bad[82 if pos==m.WINDOW+m.GAP else 450 if pos==m.WINDOW else 3]^=1
   d.parts[pos]=bad;check(d,False);d.parts[pos]=data
  print('PASS 10 corruptions rejected by both')
if __name__=='__main__':run()
