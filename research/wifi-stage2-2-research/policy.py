from trace import *
import struct
wanted={0xa42d78:'DmaRemappingCompatible',0xa42da8:'RemappingSupported',0xa42c70:'RemappingFlags'}
for k,v in wanted.items():assert p.get_data(k,len(v)*2).lower()==v.lower().encode('utf-16le')
for s in p.sections:
 data=s.get_data()
 if not s.Characteristics&32:
  for k,v in wanted.items():
   x=data.find(struct.pack('<Q',B+k))
   if x>=0:print('data',v,hex(s.VirtualAddress+x))
  continue
 for i,(op,) in enumerate(struct.iter_unpack('<I',data)):
  pc=s.VirtualAddress+i*4
  if op&0x9f000000!=0x90000000:continue
  addr=(pc&~4095)+((((op>>29)&3)|((op>>3)&0x1ffffc))-(0x200000 if op&(1<<23) else 0))*4096
  if addr!=0xa42000:continue
  for j in range(4,100,4):
   op2=struct.unpack_from('<I',data,i*4+j)[0]
   if op2>>5&31==op&31 and op2&0xffc00000==0x91000000 and (k:=addr+((op2>>10)&4095)) in wanted:
    print(hex(pc),hex(pc+j),wanted[k],rev[keys[bisect.bisect_right(keys,B+pc)-1]])
