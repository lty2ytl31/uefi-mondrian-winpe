"""Independent raw opcode census + targeted local dataflow with split branches.
No reachability, stack spills or pointer escapes inferred."""
from driver import *
from collections import Counter, defaultdict
import csv
def data(name):
 return list(csv.DictReader(open('logs/'+name+'.tsv'),delimiter='\t'))
def integer(s):return int(s[1:],0)
def wstr(i):return buf[i:i+160].decode('utf-16le','replace').split('\0')[0]
def word(i):return struct.unpack_from('<I',buf,i)[0]
def ptr(i):return struct.unpack_from('<Q',buf,i)[0]-B
def sha(x):return hashlib.sha256(Path(x).read_bytes()).hexdigest()
for label,f in [('driver',exe),('WDF','tmp/Wdf01000.sys'),('nt','ntoskrnl.exe'),('pci','pci.sys'),('hal','hal.dll'),('NetCx','netadaptercx.sys'),('ndis','ndis.sys')]:
 if label not in ('driver','WDF'):f=Path(os.environ['pe'])/f
 v=pefile.PE(str(f)).VS_FIXEDFILEINFO[0]
 print(label, '.'.join(str(x) for w in (v.FileVersionMS,v.FileVersionLS) for x in [w>>16,w&65535]),sha(f))
 if label!='driver':assert sha(f) in Path('logs/wim.log').read_text()
for addr in (0x30d8e0,0x30d9b0,0x30da00):
 print('bind',wstr(ptr(addr+8)),word(addr+16),word(addr+20),hex(ptr(addr+32)),word(addr+28 if addr==0x30d8e0 else addr+40))
for a in (0x2bd418,0x2be628,0x2bedc0,0x2bf630,0x2bfb40,0x2bfee8):
 print('parameter',wstr(ptr(a)),hex(word(a+12)),'default/min/max',word(a+24),word(a+32),word(a+40))
for a in (0x247fd8,0x248010,0x248048,0x248928,0x25c858,0x284700):print('string',hex(a),wstr(a))
machine={pc:i for sec in p.sections if sec.Characteristics&0x20000000 for pc,i in ops(sec)}
ind={int(r['RVA'],0):r for r in data('indirect')}
assert {a for a,i in machine.items() if i&0xfffffc1f in (0xd61f0000,0xd63f0000)}==set(ind)
print('executable raw words including padding',len(machine),'BR+BLR',len(ind),'exact RVA match')
slots=data('slot_inventory')
print('slot groups',Counter(i['kind'] for i in slots))
imports={int(i['offset'],0):i['name'] for i in slots if i['kind']=='IAT' and re.search('Mdl|LockedPages|UnlockPages|Contiguous|PhysicalAddress|FlushIoBuffers|SystemRoutineAddress|[dD]ma',i['name'])}
wdf={int(i['offset'],0):i['name'] for i in slots if i['kind']=='WDF'}
opsmap={int(i['offset'],0):i['name'] for i in slots if i['kind']=='DMA_OPERATIONS'}
roots={0x3332d8:'WDF',0x30dd58:'adapter',**imports}
code={}
for line in open('tmp/dis'):
 pc,op,*tail=line.split()
 code[int(pc[:-1],16)]=(op,' '.join(tail).split(', '))
def follow(pc,reg,val):
 todo=[(pc+4,reg,val,0)];visited=set()
 while todo:
  a,r,v,dist=todo.pop()
  if a not in code or dist>110 or (a,r,v) in visited:continue
  visited.add((a,r,v));op,t=code[a];dst=t[0]
  def add(k,x=r,y=v):todo.append((k,x,y,dist+1))
  if op in ('blr','br','bl','ret','udf'):
   if op in ('blr','br') and dst==r and isinstance(v,tuple):found[a].add(v)
   if op in ('blr','bl') and int(r[1:])>=19:add(a+4)
   continue
  if op in ('b','cbnz','cbz','tbnz','tbz') or op.startswith('b.'):
   if t[-1].startswith('0x'):add(int(t[-1],16)-B)
   if op!='b':add(a+4)
   continue
  if op=='mov' and t[1:]==[r] and dst.startswith('x') and dst!='xzr':add(a+4,dst,v)
  if op=='add' and len(t)==3 and t[1]==r and t[2].startswith('#') and isinstance(v,int) and re.fullmatch('x[0-9]+',dst):
   add(a+4,dst,v+integer(t[2]))
  pair=op=='ldp'
  if op in ('ldr','ldur','ldp') and re.fullmatch(r'x[0-9]+',dst):
   ptrarg=', '.join(t[2 if pair else 1:])
   match=re.fullmatch(r'\['+r+r'(?:, #(-?0x[0-9a-f]+))?\]',ptrarg)
   if match:
    for j,q in enumerate(t[:2 if pair else 1]):
     off=int(match[1] or '0',0)+j*8
     if isinstance(v,int):name=roots.get(v+off)
     elif v=='WDF':name=wdf.get(off)
     elif v=='adapter' and off==8:name='ops'
     elif v=='ops':name=opsmap.get(off)
     else:name=None
     if name and q!='xzr':
      if name not in ('WDF','ops','adapter'):name=(name,a)
      add(a+4,q,name)
  if op.startswith(('st','cmp','cmn','tst','ccmp')) or (dst not in (r,'w'+r[1:]) and not(pair and t[1]==r)):add(a+4)
found=defaultdict(set)
for pc,i in machine.items():
 if i&0x9f000000==0x90000000 and (i&31)<31 and target(pc,i) in {0x333000,0x30d000,0x28a000}:
  follow(pc,'x'+str(i&31),target(pc,i))
expected={x for x,r in ind.items() if r['target'] in (set(imports.values())|set(wdf.values())|set(opsmap.values()))}
for a,values in sorted(found.items()):
 for name,load in sorted(values):
  print('edge',hex(load),hex(a),name,'same' if name==ind[a]['target'] else 'REVIEW')
print('linear',len(expected),'branch walk',len(found),'only linear',sorted(map(hex,expected-found.keys())),'only walk',sorted(map(hex,found.keys()-expected)))
print('direct references',[(a,sum(r['target']==a for r in data('direct'))) for a in ('0x8d58','0x8fc0','0x8440','0x8720','0x77f8','0x7970')])
