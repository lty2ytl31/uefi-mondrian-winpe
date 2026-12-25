"""Re-evaluate each CPU store from the bus trace without importing the Unicorn harness."""
import csv,struct,os
from pathlib import Path
from collections import Counter
def tab(n,sig):
 b=Path("tables/"+n+".bin").read_bytes()
 assert b[:4]==sig and not sum(b)%256 and struct.unpack_from('<I',b,4)[0]==len(b)
 return b
ap=tab('MADT',b'APIC')
old=(Path(os.environ['ac'])/'APIC.aml').read_bytes()
assert len(ap)==732 and ap[10:708]==old[10:708] and ap[708:]==old[728:]==struct.pack('<BBHIQIHH',13,24,0,0,0x17110000,1,16,800)
b=tab('IORT',b'IORT')
n,q=struct.unpack_from('<II',b,36);nodes=[];ids=[]
for _ in range(n):
 t,size=struct.unpack_from('<BH',b,q);nodes.append(t)
 l,start=struct.unpack_from('<II',b,q+8)
 if t==3:
  assert struct.unpack_from('<QQI',b,q+16)==(0x15000000,0x100000,3)
  assert struct.unpack_from('<I',b,q+44)[0]==75
  ints=[struct.unpack_from('<Q',b,q+76+i*8)[0] for i in range(75)]
  assert len(set(ints))==75 and not set(ints)&set(range(800,816))
 else:
  for j in range(l):
   rid,count,sid,ref,flags=struct.unpack_from('<5I',b,q+start+j*20)
   assert (rid,count,ref,flags)==(256 if t==2 else j,0,48,0)
   ids.append(sid)
 q+=size
assert q==len(b) and nodes==[3,2,1,1] and ids==[0x1c01,224,0x2800,0x2802,0x2c00,0x2c02]
for file in Path('tables').glob('CSRT-*.bin'):
 b=tab(file.stem,b'CSRT')
 assert len(b)==288 and struct.unpack_from('<I',b,36)[0]==252
 assert struct.unpack_from('<IHH',b,60)==(228,4,2 if 'bad' in file.name else 1)
 assert struct.unpack_from('<Q',b,144)==(0x15000000,)
 assert struct.unpack_from('<III',b,216)==(10,6,96)
 for i,s in enumerate(ids[1:]+ids[:1]):
  sid,c,flags,group,ty,cb=struct.unpack_from('<HHHBBH',b,228+10*i)
  assert (sid,c,group,cb)==(s,1,[1,2,2,2,2,3][i],[74,3,3,3,3,5][i])
  ty1='type1' in file.name or ('mix' in file.name and i==5)
  assert ty==1+int(not ty1) and flags==(2 if 'scan' in file.name else int(not ty1 and 'plain' not in file.name))
print('ACPI binary parsing/checksums PASS. No ITS node. Exact 4 display SIDs, 1 UFS, 1 PCI.')
modes=Path('cases.txt').read_text().split()
matrix=csv.writer(open('logs/matrix.tsv','w'),delimiter='\t',lineterminator='\n')
matrix.writerow('scenario cold3 resume3 allStores UFSfirstChange DISPfirstChange RCnotDeny WiFiOpen WiFiConflict WiFiS2unsupported'.split())
tot=Counter()
for mode in modes:
 log=Path('logs/'+mode+'.log').read_text()
 if mode=='positive':
  assert 'LPI 1 required 1' in log;continue
 assert 'PASS 16/16' in log and 'LPI 0 required 0' in log
 tot['MSI16']+=1
 if 'raw' not in mode:assert 'interface 1 controllers []' in log
 if mode.startswith('qc') and mode!='qc-bad':assert 'platform 1' in log
 if 'model' in mode:
  assert 'caps 0x2282' in log
  assert 'match 0x2800 0x1 0xc0000225' in log or 'phase cold2 0xc0000225' in log
  tot['explicit']+=1
  if 'scan' not in mode:
   assert 'MSI after resume4 16' in log
   tot['resume4']+=1
   if 'fresh' not in mode:
    assert 'MSI after cold4 16' in log
    tot['cold4']+=1
  if 'mix' in mode and 'fresh' not in mode:
   start=0
   for event in ['cold2 SmmupV2QcCreateInitDevices','cold2 SmmupV2QcGetFirmwareSourceIdAttributes','FW3 SmmuV2QcInitializeFirmwareDomain','FW3 SmmupV2AttachDeviceDomain','cold3 SmmupV2EnableIommu']:
    start=log.index(event,start)+len(event)
   tot['orderedChain']+=1
  if 'dma' in mode:assert '6 invalidation/sync sequences' in log
  if 'raw' in mode:assert 'FSR 0x402 handled 1' in log and 'FSR 0x400 handled 0' in log
  if mode=='qc-model-s1':assert 'S1 standalone AllocateDomain 0xc0000001' in log
 rows=list(csv.DictReader(open('logs/'+mode+'.tsv'),delimiter='\t'))
 counts=Counter();first={};seen=Counter()
 initial={0x800:0x800000e0,0x80c:0x84022800,0x810:0x80001c01,0xc00:74,0xc0c:3,0xc10:5,0x100c:0x1f000,0x1128:0x10000,0x1014:0x1f300,0:0x200406}
 r=initial.copy()
 for j,row in enumerate(rows):
  step=row['step'];x=int(row['offset'],0);v=int(row['new'],0)
  assert j==int(row['index0']) and int(row['n0'])==counts[step]
  counts[step]+=1
  if x in initial or 0x800<=x<0x1200:assert r.get(x,0)==int(row['old'],0)
  r[x]=v
  for sid in (0xe0,0x2800,0x2802,0x2c00,0x2c02,0x1c00,0x1c01):
   col=row[hex(sid)]
   hits=[(k-0x800) for k,m in r.items() if 0x800<=k<0x9c4 and m&0x80000000 and ((m|m>>16)&32767)==((sid|m>>16)&32767)]
   if not hits:assert col==('deny' if r[0]&1024 else 'OPEN')
   elif len(hits)>1:assert col=='CONFLICT'
   else:
    slot=hits[0];s=r[0xc00+slot];cb=s&255
    if s&0x30000:assert col==['','OPEN','deny','undefined'][s>>16&3]
    else:
     assert col.rstrip('*')=='%d:T%d'%(slot//4,cb)
     if sid==0x1c01 and (r[4096+4*cb]>>16&3)==0:seen['s2']+=1
  if row['0xe0']!='0:T74':first.setdefault('U',j)
  if any(row[hex(i)]!='3:T3' for i in ids[2:]):first.setdefault('D',j)
  if row['0x1c00']!='deny':seen['RC']+=1
  seen[row['0x1c01']]+=1
 if rows:
  assert len(first)==2
  for which in ('cold3','resume3'):
   chunk=[t for t in rows if t['step']==which]
   if chunk:
    assert chunk[0]['new']==('0x201a36' if 'legacy' in mode else '0x201e36')
    assert len([t for t in chunk if 'SmmupV2ConfigSmr+0x8c'==t['function']])==113
    assert len([t for t in chunk if 'SmmupV2ConfigSmr+0x9c'==t['function']])==113
  assert bool(seen['RC'])==('legacy' in mode)
  tot['trajectories']+=1
 if mode=='qc-model':
  assert counts['cold3']==counts['resume3']==428 and first=={'U':2,'D':5}
  assert [rows[k]['offset'] for k in (2,5,6,118,120,189,196,202,204)]==['0x800','0x80c','0x810','0x100c','0x1014','0x1128','0xc00','0xc0c','0xc10']
 if mode=='qc-model-fw-mix':
  assert rows[39]['offset']=='0xc00' and rows[39]['new']=='0x2' and rows[40]['0x1c01']=='CONFLICT'
 if mode=='qc-model-fw-plain-adopt':assert seen['OPEN'] and 'adoption flag4 2 0xc000000d' in log
 matrix.writerow([mode,counts['cold3'],counts['resume3'],len(rows),first.get('U','-'),first.get('D','-'),seen['RC'],seen['OPEN'],seen['CONFLICT'],seen['s2']])
 tot['stores']+=len(rows)
print(len(modes),'cases including negative controls',dict(tot))
scan=Path('logs/qc-model-fw-type1-scan.log').read_text()
assert "'scan-cold2': 113" in scan and scan.count('type 1 next skip')==3
assert tot==dict(MSI16=18,stores=12221,explicit=15,resume4=14,cold4=13,trajectories=14,orderedChain=3)
print('PASS reproducibility and expected-negative checks. Hardware gate NO-GO.')
