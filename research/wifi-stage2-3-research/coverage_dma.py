"""Join local static evidence with instruction hits and actual indirect destinations."""
from pathlib import Path
from collections import Counter,defaultdict
import csv
d=Path('logs')
def data(n):return list(csv.DictReader(open(d/(n+'.tsv')),delimiter='\t'))
traces=defaultdict(list); seen=defaultdict(set);passed=[];pages=0
for e in data('edges'):traces[e['call']].append(e)
for line in (d/'life.log').read_text().splitlines():
 if line.startswith('CASE '):case='/'.join(line.split()[1:])
 if line.startswith(' exact '):
  for pc in line.split()[1].split(','):seen[hex(int(pc,16))].add(case)
 if line.startswith(' model page'):pages+=int(line.split()[-1])
 if line.startswith('PASS '):
  assert '/'.join(line.split()[1:])==case;passed.append(case)
assert len(passed)==len(set(passed))==69
print('lifecycle',len(passed),'unique instruction hook addresses incl stub entries',len(seen),'4K page instances in software oracle',pages)
print('entry boundary counts',Counter(x['boundary'] for x in data('entries')))
print('distinct entry/stop',Counter(t for a,b,t in set((i['entry'],i['stop'],i['boundary']) for i in data('entries'))))
mapping=dict(IoAllocateMdl='mdl',MmBuildMdlForNonPagedPool='build',MmUnlockPages='unlock',IoFreeMdl='freemdl',AllocateCommonBufferWithBounds='bounded',MmAllocateContiguousMemorySpecifyCache='contig',MmGetPhysicalAddress='pa',FreeCommonBuffer='free',MmFreeContiguousMemorySpecifyCache='freepa',WdfDmaEnablerCreate='create',WdfDmaEnablerWdmGetDmaAdapter='get',MmUnmapLockedPages='unmapmdl',MmMapLockedPagesSpecifyCache='mapmdl',KeFlushIoBuffers='flush',MmGetSystemRoutineAddress='routine')
accepted={}
for line in (d/'crosscheck.log').read_text().splitlines():
 if line.startswith('edge '):
  _,load,pc,target,match=line.split()
  assert match=='same' and pc in seen and {r['target'] for r in traces[pc]}=={mapping[target]},line
  accepted[pc]=target
assert len(accepted)==38
with open(d/'confirmed.tsv','w') as f:
 t=csv.writer(f,delimiter='\t',lineterminator='\n');t.writerow(['call','name','destination','invocations','case_base'])
 for pc,name in accepted.items():
  t.writerow([pc,name,mapping[name],sum(int(i['count']) for i in traces[pc]),','.join(sorted(seen[pc]))])
print('static x runtime',len(accepted),Counter(accepted.values()))
direct=data('direct')
with open(d/'wrappers.tsv','w') as f:
 t=csv.writer(f,delimiter='\t',lineterminator='\n');t.writerow(['call','target','case_base'])
 for target in (0x8440,0x8720,0x8d58,0x8fc0,0x77f8,0x7970,0x77f0,0x7968):
  calls=[i['RVA'] for i in direct if i['target']==hex(target)]
  hits=sum(bool(seen.get(a)) for a in calls)
  print(hex(target),hits,'of',len(calls))
  if target in (0x8440,0x8720,0x8d58,0x8fc0):assert hits==len(calls)
  for a in calls:t.writerow([a,hex(target),','.join(sorted(seen.get(a,()))) or 'not hit'])
offsets=data('offsets')
print('offset overlaps (not calls by identity)',Counter(i['provenance'] for i in offsets))
with open(d/'offset_review.tsv','w') as f:
 t=csv.writer(f,delimiter='\t',lineterminator='\n');t.writerow(['call','offset','status','observed'])
 for i in offsets:
  pc=i['indirect_call'];dest={r['target'] for r in traces[pc]}
  status=accepted.get(pc)
  if not status:
   if i['provenance']=='WDF':status='other-WDF'
   elif dest:status='different-in-replay'
   elif i['slot_load']=='0xa1a4':status='other-global-30dcb0'
   else:status='unproven'
  t.writerow([pc,i['offset'],status,','.join(sorted(dest))])
print('offset review',Counter(x['status'] for x in data('offset_review')))
for name,k,n in [('dma','',13),('irq','create calls',15),('bus','queries',16)]:
 a=sum(k in s for s in (d/(name+'.log')).read_text().splitlines());assert a==n;print(name,a)
print('PASS consistency checks. No complete path or physical safety claim.')
