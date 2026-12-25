from trace import *
import struct
target=sym[sys.argv[1]]
for s in p.sections:
 if not s.Characteristics&32:continue
 buf=s.get_data()
 va=B+s.VirtualAddress
 for i,(op,) in enumerate(struct.iter_unpack('<I',buf)):
  pc=va+i*4
  if op&0x9f000000!=0x90000000:continue
  addr=(pc&~4095)+((((op>>29)&3)|((op>>3)&0x1ffffc))-(0x200000 if op&(1<<23) else 0))*4096
  if addr!=target&~4095:continue
  for j in range(4,min(96,len(buf)-i*4),4):
   op2=struct.unpack_from('<I',buf,i*4+j)[0]
   if op2>>5&31!=op&31:continue
   if op2&0x3b000000==0x39000000:scale=op2>>30
   elif op2&0xff000000==0x91000000:scale=0
   else:continue
   if addr+((op2>>10&4095)<<scale)==target:print(hex(pc-B),hex(pc+j-B),hex(op2),rev[keys[bisect.bisect_right(keys,pc)-1]])
for s in p.sections:
 if not s.Characteristics&32:continue
 va=B+s.VirtualAddress
 for i,(op,) in enumerate(struct.iter_unpack('<I',s.get_data())):
  if op>>26 not in [5,37]:continue
  pc=va+i*4
  if pc+((op&0x3ffffff)-(0x4000000 if op&0x2000000 else 0))*4==target:print('CALL',hex(pc-B),rev[keys[bisect.bisect_right(keys,pc)-1]])
