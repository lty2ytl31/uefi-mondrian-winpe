import os,pefile,subprocess as sp,re,sys,bisect,hashlib
name=os.getenv('MOD','ntkrnlmp')
fn=os.path.join(os.environ['pe'],dict(ntkrnlmp='ntoskrnl.exe',pci='pci.sys',hal='hal.dll')[name])
p=pefile.PE(fn,fast_load=True)
B=p.OPTIONAL_HEADER.ImageBase
sym={n:B+p.sections[int(s)-1].VirtualAddress+int(o) for n,s,o in re.findall(r'\x60([^\n]*)\x60\n\s+flags = [^,\n]*, addr = (\d+):(\d+)',open(os.path.join(os.environ['rev'], name+'.pdb.txt')).read()) if 0<int(s)<=len(p.sections)}
rev={v:k for k,v in sym.items()}
keys=sorted(rev)
def dump(n):
 a=sym[n];b=keys[bisect.bisect_right(keys,a)]
 print(n,hex(a-B),b-a)
 regs={}
 prev=None
 for l in sp.check_output(['llvm-objdump','-d','--no-show-raw-insn','--start-address='+hex(a),'--stop-address='+hex(b),fn],text=True).splitlines():
  m=re.match(r'\s*([0-9a-f]+):\s+(\S+)\s*(.*)',l)
  if not m: continue
  addr,op,args=m.groups();addr=int(addr,16)
  args=args.split(' <')[0]
  if op=='adrp':
   t=args.split(', ')
   regs[t[0]]=int(t[1].split()[0],16)
  elif op.startswith(("ld","st","add")) and prev=="adrp":
   r=re.search(r'(x\d+)(?:, #(0x[\da-f]+|\d+))?\]?$',args)
   if r and r[1] in regs:
    val=regs[r[1]]+int(r[2] or '0',0)
    if val in rev: args+=' @'+rev[val]
  prev=op
  args=re.sub(r'0x14[0-9a-f]{7}',lambda m:rev.get(int(m[0],16),'+'+hex(int(m[0],16)-a)),args)
  print('%04x'%(addr-a),op,args)
if __name__=='__main__':
 for n in sys.argv[1:]:
  if n=='check':
   p.parse_data_directories(directories=[0,6]);print(name,hashlib.sha256(p.__data__).hexdigest(),hex(B))
   ex=[s for s in p.DIRECTORY_ENTRY_EXPORT.symbols if s.name and s.name.decode() in sym and not s.forwarder] if hasattr(p,'DIRECTORY_ENTRY_EXPORT') else []
   print('exports same name,RVA match',len(ex),sum(s.address+B==sym[s.name.decode()] for s in ex))
   print([str(e.entry)[:220] for e in p.DIRECTORY_ENTRY_DEBUG if e.struct.Type==2])
  elif n.startswith('?'):
   for k,v in sorted(sym.items(),key=lambda t:t[1]):
    if re.search(n[1:],k,re.I): print('%x'%(v-B),k)
  else:dump(n)
