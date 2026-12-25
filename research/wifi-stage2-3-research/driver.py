import pefile,os,re,struct,hashlib,subprocess
from pathlib import Path
q=Path(os.environ['q']);wd=Path(os.environ['wd'])
exe=q/'qcwlan8280.sys'
p=pefile.PE(str(exe));B=p.OPTIONAL_HEADER.ImageBase
buf=p.get_memory_mapped_image()
assert hashlib.sha256(exe.read_bytes()).hexdigest()=='aa48b6d60275c041711f06ad59ab921eb605e6d004fc1d079f9613c396458cbe'
def dis(x,y):
 return subprocess.check_output(['llvm-objdump','-d','--no-show-raw-insn','--start-address='+hex(B+x),'--stop-address='+hex(B+y),str(exe)],text=True).replace("140","140")
def ops(s):
 for i,(op,) in enumerate(struct.iter_unpack('<I',s.get_data())):yield s.VirtualAddress+i*4,op
def target(pc,op):
 return (pc&~4095)+((((op>>29)&3)|((op>>3)&0x1ffffc))-(0x200000 if op&(1<<23) else 0))*4096
def refs(address):
 for s in p.sections:
  if not s.Characteristics&32:continue
  for pc,op in ops(s):
   if op&0x9f000000!=0x90000000:continue
   page=target(pc,op)
   if page!=address&~4095:continue
   for j in range(4,80,4):
    op2=struct.unpack_from('<I',buf,pc+j)[0]
    if op2>>5&31!=op&31:continue
    if op2&0x3b000000==0x39000000:scale=op2>>30
    elif op2&0xff000000==0x91000000:scale=0
    else:continue
    if page+((op2>>10&4095)<<scale)==address:yield pc+j,op2&31
if __name__=='__main__':
 names={int(i)*8:n for n,i in re.findall(r'(Wdf\w+)TableIndex\s*=\s*(\d+)',(wd/'wdffuncenum.h').read_text())}
 for d in p.DIRECTORY_ENTRY_IMPORT:
  for i in d.imports:
   print('import',d.dll.decode(),i.name.decode(),hex(i.address-B))
   if re.search('PhysicalAddress|Contiguous',i.name.decode()):print(i.name,sorted({hex(x) for x,r in refs(i.address-B)}))
 print('enabler-name',[(hex(x),r) for x,r in refs(0x20b278)])
 hits={}
 for pc,reg in refs(0x3332d8):
  for j in range(4,96,4):
   op,=struct.unpack_from('<I',buf,pc+j)
   if (op>>5)&31==reg and op&0xffc00000==0xf9400000:
    off=((op>>10)&4095)*8
    if off in names and re.search('Dma|CommonBuffer|Scatter',names[off]):hits[pc+j]=(hex(pc),names[off])
    break
   if op&31==reg and op&0xffc00000==0xf9400000:break
 for k,v in sorted(hits.items()):print('wdf',hex(k),*v)
