from look import *
import csv
from collections import Counter
def table(n,cols):
 t=csv.writer(open('logs/'+n+'.tsv','w'),delimiter='\t',lineterminator='\n')
 t.writerow(cols.split());return t
wdft={int(i)*8:n for n,i in re.findall(r'(Wdf\w+)TableIndex\s*=\s*(\d+)',(wd/'wdffuncenum.h').read_text())}
dmare=re.compile('Wdf(Dma|CommonBuffer)')
opsdef=(Path(os.environ['km'])/'wdm.h').read_text().split('typedef struct _DMA_OPERATIONS {')[1].split('} DMA_OPERATIONS;')[0]
wdm={8*i:name for i,name in enumerate(re.findall(r'\b(\w+);',opsdef)) if i}
assert wdm[272]=='AllocateCommonBufferWithBounds' and wdm[24]=='FreeCommonBuffer'
net={0x3a0380+int(i)*8:n for n,i in re.findall(r'(Net\w+)TableIndex\s*=\s*(\d+)',(Path(os.environ['km'])/'netcx/kmdf/adapter/2.2/netfuncenum.h').read_text())}
wifi={0x3a0760+int(i)*8:n for n,i in re.findall(r'(Wifi\w+)TableIndex\s*=\s*(\d+)',(Path(os.environ['km'])/'wificx/1.0/wififuncenum.h').read_text())}
assert len(wifi)==39 and len(net)==124
imports={i.address-B:i.name.decode() for d in p.DIRECTORY_ENTRY_IMPORT for i in d.imports}
guard=p.DIRECTORY_ENTRY_LOAD_CONFIG.struct.GuardCFCheckFunctionPointer-B
assert guard==0x28a488
globals_={0x3332d8:'WDF',0x30dd58:'adapter',0x30dd48:'enabler36',0x30dd50:'enabler',0x2bca90:'allocflag',0x30dd40:'wideflag'}
calls=table('indirect','RVA pdata_origin instruction provenance load_site target')
ld=table('access','RVA pdata_origin global direction insn')
edges=table('direct','RVA pdata_origin target')
cand=table('offsets','slot_load indirect_call register offset WDF_if_table WDM_if_table provenance')
sites=defaultdict(list);loads=defaultdict(list);cnt=Counter()
r={};startset=set(starts)
def canon(i):return i.replace('w','x') if i.startswith('w') else i
def fetch(base,imm,pc):
 if type(base)==int:
  a=base+imm
  if a in globals_ or a in imports:ld.writerow([hex(pc),hex(fn(pc)),globals_.get(a,imports.get(a)),'load',line.strip()])
  if a==guard:return ('CFG',a,pc,'GuardCFCheck')
  if a in wifi:return ('WifiCx',a,pc,wifi[a])
  if a in net:return ('NetCx',a,pc,net[a])
  if a in imports:return ('import',a,pc,imports[a])
  if a in globals_:return globals_[a]
 if base=='WDF':return ('WDF',imm,pc,wdft.get(imm,'?'))
 if base=='adapter' and imm==8:return 'DMA_OP'
 if base=='DMA_OP':return ('WDM',imm,pc,wdm.get(imm,'?'))
 return ('unknown',imm,pc,'?')
for line in open('tmp/dis'):
 s=line.split()
 if len(s)<2:continue
 pc=int(s[0][:-1],16);op=s[1];cnt['words']+=1
 if pc in startset:r.clear()
 args=' '.join(s[2:]);vals=args.split(', ');dst=canon(vals[0]);val=None
 if op in ['blr','br','bl','b']:
  if op in ('blr','br'):
   t=r.get(dst)
   if type(t)!=tuple:t=('unresolved',-1,0,'?')
   k,imm,x,name=t;cnt[k]+=1
   calls.writerow([hex(pc),hex(fn(pc)),args,k,hex(x),name])
   sites[name].append(pc)
   if (imm in wdft and dmare.match(wdft[imm])) or imm in wdm:
    cand.writerow([hex(x),hex(pc),dst,hex(imm),wdft.get(imm,'-'),wdm.get(imm,'-'),k])
  else:
   target=int(vals[0],16)-B;edges.writerow([hex(pc),hex(fn(pc)),hex(target)])
  if op in ['bl','blr']:
   for j in range(18):r.pop('x'+str(j),None)
  continue
 if op=='adrp' or op=='adr':val=int(vals[1],16)-B
 elif op=='mov' and len(vals)==2:
  val=r.get(vals[1])
 elif op in ('add','sub') and vals[2].startswith('#'):
  bp=r.get(vals[1])
  if type(bp)==int:val=bp+int(vals[2][1:],0)*(1 if op=='add' else -1)*(4096 if len(vals)>3 else 1)
 elif op.startswith(('ldr','ldur','ldp','str','stur','stp','ldar')):
  mm=re.search(r'\[(x\d+)(?:, #(-?0x[0-9a-f]+))?\]',args)
  if mm:
   bp=r.get(mm[1]);imm=int(mm[2] or '0',0)
   for j,reg in enumerate(vals[:2 if op in ('ldp','stp') else 1]):
    off=imm+j*(8 if reg[0]=='x' else 4)
    if op.startswith('st'):
     if type(bp)==int and bp+off in globals_:ld.writerow([hex(pc),hex(fn(pc)),globals_[bp+off],'store',line.strip()])
    else:
     tag=fetch(bp,off,pc)
     if type(tag)==tuple and tag[0]!='unknown':loads[tag[-1]].append(pc)
     r[canon(reg)]=tag
   continue
  if op=='ldp':r.pop(canon(vals[1]),None)
 if op.startswith(('st','b.','cb','tb','cmp','cmn','tst','ret','ccmp')):continue
 if val is None:r.pop(dst,None)
 else:r[dst]=val
out=table('slot_inventory','kind offset index name loads resolved_indirect_sites')
for group,d in [('WDF',wdft),('DMA_OPERATIONS',wdm),('IAT',imports),('NetCx',net),('WifiCx',wifi)]:
 for x,name in sorted(d.items()):
  if group=='WDF' and not dmare.match(name):continue
  out.writerow([group,hex(x),(x-{'NetCx':0x3a0380,'WifiCx':0x3a0760}.get(group,0))//8 if group!='IAT' else '-',name,','.join(map(hex,loads[name])) or '-',','.join(map(hex,sites[name])) or '-'])
print(cnt)
