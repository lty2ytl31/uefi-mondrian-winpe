"""Only emulated PnP policy selection. No host registry, kernel or device access."""
from trace import *
import unicorn as u,struct
from unicorn.arm64_const import UC_ARM64_REG_X0 as X,UC_ARM64_REG_SP as SP,UC_ARM64_REG_LR as LR,UC_ARM64_REG_PC as PC
assert hashlib.sha256(p.__data__).hexdigest()=='db0c8b367c1927eb4d39d922cb54da4621e9b3c241e2655d33c5ecd46719aa13'
a=u.Uc(u.UC_ARCH_ARM64,u.UC_MODE_ARM)
a.mem_map(B,p.OPTIONAL_HEADER.SizeOfImage);a.mem_write(B,p.get_memory_mapped_image())
a.mem_map(0x100000,0x100000)
def put(at,v,n=8):a.mem_write(at,v.to_bytes(n,'little'))
def get(at,n=8):return int.from_bytes(a.mem_read(at,n),'little')
def arg(i):return a.reg_read(X+i)
def text(x):return bytes(a.mem_read(x,76)).decode('utf-16le','ignore').split(chr(0))[0]
ctx,dev,ext,pdo,aux,dn,thread=range(0x110000,0x117000,4096)
def stub(mu,pc,n,s):
 global saved
 v=0
 if s.startswith('__security') or s=='_guard_check_icall_no_overrides':v=arg(0)
 elif s=='PipOpenServiceEnumKeys':put(arg(2),arg(0))
 elif s=='IopOpenRegistryKeyEx':
  key=text(get(arg(2)+8))
  assert key in ('Parameters','DMA Management'),key
  put(arg(0),arg(1))
 elif s=='_CmOpenDeviceRegKey':put(arg(6),0x1c0000)
 elif s=='PnpGetRegistryDword':
  k=text(arg(1));reads.append(k)
  val=reg.get((arg(0),k))
  if val is None:v=0xc0000034
  else:put(arg(2),val,4)
 elif s=='PipDmgIsDmaVerifierEnabled':v=verifier
 elif s=='PiIommuIsDeviceExternal':v=external
 elif s=='_PnpSetObjectProperty':
  if arg(5)==sym['DEVPKEY_Device_DmaRemappingPolicy']:saved=get(arg(7),4) if arg(7) else 0
  else:assert arg(5)==sym['DEVPKEY_Device_AtsSettings']
 elif s=='cap':
  assert arg(0)==0x1b0000;capcalls.append(1);v=cap
 elif s=='KeLeaveCriticalRegion':put(thread+0x1dc,1,2)
 mu.reg_write(X,v);mu.reg_write(PC,mu.reg_read(LR))
for f in ('__security_push_cookie __security_pop_cookie PipOpenServiceEnumKeys IopOpenRegistryKeyEx _CmOpenDeviceRegKey PnpGetRegistryDword PipDmgIsDmaVerifierEnabled PiIommuIsDeviceExternal ExAcquireResourceSharedLite ExReleaseResourceLite KeLeaveCriticalRegion IopApplyMutableTagToRegistryKey ZwClose _PnpSetObjectProperty PnpTraceDmaGuardDevicePolicy _guard_check_icall_no_overrides cap').split():
 addr=0x180000 if f=='cap' else sym[f]
 a.hook_add(u.UC_HOOK_CODE,stub,f,begin=addr,end=addr)
# Simulated HAL notification callback, independently vary capability.
put(sym['HalPrivateDispatchTable']+0x4a8,0x180000)
cases=[
 ('service-opt-in',None,None,[1],2),('opt-in-no-controller',None,None,[1],2,0,0,0),
 ('device-opt-out',0,1,[1],1),('device-opt-in',1,None,[0],2),
 ('internal-conditional',1,1,[1],0),('external-conditional',1,1,[0],2,1),
 ('verifier-conditional',1,1,[0],2,0,1),('other-flag-bit',1,2,[0],2),
 ('invalid-support',2,0,[1],2),('flags-only',None,1,[1],2),
 ('unconfigured',None,None,[None],0),('bad-service',None,None,[4],0),
 ('service-zero',None,None,[0],1),('service-three',None,None,[3],2),
 ('service-two-internal',None,None,[2],0),('service-two-external',None,None,[2],2,1),
 ('service-two-verifier',None,None,[2],2,0,1),('second-driver-veto',None,None,[1,0],1),
 ('second-driver-conditional',None,None,[1,2],0),('other-unspecified',None,None,[1,None],2),
 ('preclassified-deny',1,None,[1],1,0,0,1,1),('preclassified-opt',0,None,[0],2,0,0,1,2),
 ('preclassified-dev',0,None,[0],2,0,0,1,3),('absent-extension',1,0,[1],None,0,0,1,4)]
for label,sup,flags,svcs,expect,*extra in cases:
 external,verifier,cap,pre=extra+[0,0,1,0][len(extra):]
 reads=[];capcalls=[];saved=None
 a.mem_write(ctx,bytes(0x20000))
 put(ctx,dev);put(dev+0x2d0,ext if pre!=4 else 0);put(dev+0x20,pdo);put(pdo+0x138,aux);put(aux+0x28,dn)
 put(ext,0x1b0000);put(ext+0x10,16 if pre==1 else 0,1);put(ext+0x11,2 if pre==2 else 0,1);put(dev+0x230,(pre==3)<<20,4)
 put(0x140988,thread);put(thread+0x1dc,1,2)
 reg={(0x1c0000,'RemappingFlags'):flags,(0x1c0000,'RemappingSupported'):sup}
 for i,z in enumerate(svcs):
  node=0x120000+i*0x200;put(ctx+0x28+i*8,node);put(node,node+0x40);put(node+0x70,node+0x80)
  reg[(node+0x98,'DmaRemappingCompatible')]=z
 a.reg_write(SP,0x1fe000);a.reg_write(LR,0x100000);a.reg_write(X,ctx);a.reg_write(X+1,0);a.reg_write(X+18,0x140000)
 try:a.emu_start(sym['PiDmaGuardProcessPreAddDevice'],0x100000,count=10000)
 except Exception:print(label,hex(a.reg_read(PC)),hex(a.reg_read(LR)));raise
 assert a.reg_read(PC)==0x100000 and not arg(0)
 bit=get(ext+0x10,1)&1
 print(label,sup,flags,svcs,'ext/ver/hal',external,verifier,cap,'saved',saved,'capcalls',len(capcalls),'bit0',bit,'read',*reads)
 assert saved==expect and bit==(expect==2 and cap) and len(capcalls)==(expect==2)
 if sup in [0,1] and pre==0:assert 'DmaRemappingCompatible' not in reads
print('PASS',len(cases))
