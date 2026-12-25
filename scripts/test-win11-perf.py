#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run linked BDS and ArmCpuDxe probes together. All timing and devices synthetic."""
from pathlib import Path
import re, struct, runpy, sys, pefile
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_X0 as X0, UC_ARM64_REG_X30 as LR

if not __debug__:
    raise RuntimeError("assertions required")
emu = runpy.run_path('scripts/test-winpe-ddr16.py')
root = Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
BASE, END = emu['BASE'], emu['END']
bds, cpu, menu = [next(root.rglob('DEBUG/'+x+'.dll')) for x in ('BdsDxe','ArmCpuDxe','BootManagerMenuApp')]
CB = 0x500000
DRAM, FB = 0x10000000, 0xb8000000
EPS, CC, DP = 0x17d91000, 0xaf08000, 0xae36000
CLOCK = [CC+i for i in (4096,0xa4,12,36,40,4)]
def load(path,base):
    return pefile.PE(str(path)).get_memory_mapped_image(ImageBase=base)
cv = load(cpu,CB)
bv = load(bds,BASE)
sym = {k:v-BASE+CB for k,v in emu['Arm'](cpu).addr.items()}
def unpack(d,off,n=1):
    return struct.unpack_from('<%dI'%n,d,off)
def cpu_symbols():
    a = emu['Arm'](menu)
    guid = cv[sym['mK60PerfGuid']-CB:][:16]
    assert a.read(a.addr['mK60PerfGuid'],16)==guid and guid in bv
    assert unpack(cv,sym['K60ProbeLoad']-CB,2)==(0xb9400000,0xd65f03c0)
    assert struct.unpack_from('<Q',cv,sym['mK60Perf']-CB)[0]==sym['K60SafeRead']
    assert unpack(cv,sym['K60ProbeStore']-CB,3)==(0xb9000001,0xd5033f9f,0xd65f03c0)
    assert struct.unpack_from('<Q',cv,sym['mK60Perf']-CB+344)[0]==sym['K60EveryFrame']
    return guid

guid = cpu_symbols()
def check_menu(lines):
    # Exercise the actual menu sizing routine with a mocked text console.
    # Its caller uses a centered popup. Verify that the original popup and
    # all three new lines fit inside the single console scaling operation.
    for cols,rows,width,height,expected in [(180,168,40,14,True),(80,25,62,15,True),
                                              (40,25,38,15,False),(80,18,62,15,False)]:
        a=emu['Arm'](menu)
        st,bs,out,perf=0x301000,0x302000,0x303000,0x304000
        for name,p in [('gST',st),('gBS',bs)]:a.ptr(a.addr[name],p)
        a.ptr(st+64,out)
        a.ptr(out+72,out+256)
        a.ptr(out+24,END+8)
        a.ptr(out+40,END+12)
        a.ptr(bs+320,END+4)
        for i,line in enumerate(lines):a.write(perf+8+i*112,line.encode('utf-16le'))
        start=(rows-height)//2
        printed,colors,scale=[],[],[]
        def stub(mu,pc,size,user):
            x,y,z,h=[a.arg(i) for i in range(4)]
            if pc==END+4:
                assert a.read(x,16)==guid
                a.ptr(z,perf)
            elif pc==END+8:
                assert x==out
                a.ptr(z,cols)
                a.ptr(h,rows)
            elif pc==END+12:colors.append(y)
            elif pc==a.addr['PrintStringAt']:
                printed.append((x,y,a.read(z,112).decode('utf-16le').split(chr(0))[0]))
            else:scale.append((x,y,z,h))
            mu.reg_write(X0,0)
            mu.reg_write(PC,mu.reg_read(LR))
        for addr in [END+4,END+8,END+12,a.addr['PrintStringAt'],a.addr['ScaleConsoleRegion']]:
            a.uc.hook_add(uc.UC_HOOK_CODE,stub,begin=addr,end=addr)
        a.run(a.addr['ScaleK60Performance'],END,start,width,height,7)
        assert a.arg(0)==expected
        if expected:
            span=max(width,*map(len,lines))
            left=(cols-span)//2
            assert scale==[(left,start-3,span,height+3)] and colors==[11,7]
            assert printed==[(left,start-3+i,line) for i,line in enumerate(lines)]
            assert left<=(cols-width)//2 and (cols-width)//2+width<=left+span<=cols
        else:assert not printed and not colors and not scale
    print('PASS linked ARM64 BootManagerMenu: 2 centered, 2 narrow/short fallbacks')

AR,ONE,SLOW,NA=DP+0x2b4,0x80000001,0x8000003c,0xffffffff
updates='switch two off off60 zero-count reserved badversion badte changedar writeprotected writefault readfault mismatch reverted noif cold unsupported clockdrop lateversion lateoff'.split()
def run(case,hz):
    a = emu['Arm'](bds)
    m = a.uc
    m.mem_map(CB,0x100000)
    a.write(CB,cv)
    a.write(BASE,bv)
    bs,tab,gop,hob=0x302000,0x303000,0x304000,0x305000
    a.ptr(a.addr['gBS'],bs)
    a.write(hob,struct.pack('<HHI',4,0x330,0))
    a.ptr(hob+24,1)
    a.ptr(hob+0x328,0 if case=='panel' else 0x42020a)
    a.ptr(gop+24,gop+256)
    a.ptr(gop+264,gop+512)
    a.ptr(gop+280,FB)
    a.ptr(gop+288,1440*3200*4)
    a.write(gop+516,struct.pack('<III',1440,3200,1))
    a.ptr(gop+544,1441 if case=='pitch' else 1440)
    now,level,alloc,tables,reads=[0],[],[],[],[]
    perf=sym['mK60Perf']
    for pa,n in [(0xae00000,4096),(DP,4096),(CC,8192),(EPS,12288)]:
        m.mem_map(pa,n)
    old={'off':0,'off60':60,'zero-count':0x80000000,'two':0x80000002,
         'reserved':0x8001003c}.get(case,SLOW if case in updates or case in ('power','panel') else ONE)
    ar=[old]
    events,writes=[],[]
    def device(mu,kind,p,size,val,user):
        assert size==4
        if kind==uc.UC_MEM_WRITE:
            assert not writes and p==AR and val==ONE
            assert mu.reg_read(PC)==sym['K60ProbeStore']
            assert reads[-1]==AR and ar[0]==old
            writes.append((p,val,now[0]))
            events.append(('W',val))
            if case!='mismatch':ar[0]=val
            return
        assert kind==uc.UC_MEM_READ,(kind,hex(p))
        reads.append(p)
        frame=(now[0]*hz)//19200000
        if p>=EPS:
            d,off=divmod(p-EPS,4096)
            lut=[0x70000,0x40070032,0x40070000+(94,128,156)[d],0x40070000+(94,128,156)[d]]
            if case=='badlut':lut[1]=0xffffffff
            if case=='reverse':lut[2]=0x40070010
            v={0:0 if case=='disabled' else 1,0x320:40 if case=='index' else 7 if case=='end' else 2,
               0x20:(94,100,156)[d],**{256+i*4:n for i,n in enumerate(lut)}}[off]
            if case=='changed' and off==0x320 and reads.count(p)>1:v=1
        elif p in CLOCK:v=0 if case=='power' else (0xf822f000 if p==CLOCK[0] else 1)
        else:
            v={0xae00000:0x80050000,DP+0x284:1,DP+0x288:0x180064,DP+0x28c:0xfff0,
               DP+0x2b4:0x80000001,DP+0x298:(((frame+65534)&65535)<<16)|3377,
               DP+0x2b0:3200,DP+0xac:frame if case!='rdonly' else 0}[p]
            if p==AR:
                if case=='changedar' and reads.count(p)==2:ar[0]=0
                if case=='reverted' and reads.count(p)==5:ar[0]=SLOW
                v=ar[0]
                events.append(('R',v))
            if case=='badversion' and p==0xae00000:v=0x80040000
            if case=='badte' and p==DP+0x284:v=0
            if case=='unsupported' and p==DP+0x288:v=0x180062
            if case in updates and p==DP+0xac:
                # No INTF updates until the store. RD alone must not generate IF.
                v=((now[0]-writes[0][2])*hz)//19200000 if writes and case!='noif' else 0
            if case=='drift' and p==DP+0xac:v=(now[0]*90)//19200000
            if case=='gone' and p==DP+0x298 and frame>=1:v=0xffffffff
        if case=='clockdrop' and p==CLOCK[1] and reads.count(p)==2:v=0
        if case=='lateversion' and p==0xae00000 and reads.count(p)==2:v=0x80040000
        if case=='lateoff' and p==DP+0x284 and reads.count(p)==2:v=0
        if case=='ones':v=0xffffffff
        if case=='zero':v=0
        a.write(p,struct.pack('<I',v))
    for pa,n in [(0xae00000,0x110000),(EPS,12288)]:
        m.hook_add(uc.UC_HOOK_MEM_READ|uc.UC_HOOK_MEM_WRITE,device,begin=pa,end=pa+n-1)
    def hook(addr,cb):
        m.hook_add(uc.UC_HOOK_CODE,cb,begin=addr,end=addr)
    par=[0]
    def sysreg(mu,pc,size,user):
        op=unpack(a.read(pc,4),0)[0]
        code=op&~31
        if code==0xd5384240:v=8 if case=='el2' else 4
        elif code==0xd538c000:v=0 if case=='vbar' else sym['ExceptionHandlersStart']
        elif code==0xd5387400:
            v=par[0]
            if case=='nomap':v=1
            if case=='wrongpa':v+=4096
            if case=='normal':v|=0xff<<56
        elif code in (0xd5087800,0xd5087820,0xd5187400):
            par[0]=a.arg(op&31)&~4095
            if code==0xd5087820:
                assert a.arg(op&31)==AR
                if case=='writeprotected':par[0]=1
            v=None
        elif code==0xd53be000:v=24000000 if case=='freq' else 19200000
        elif code==0xd53be020:
            v=now[0]
            if case!='stuck':now[0]+=960
        else:raise AssertionError(hex(op))
        if v is not None:mu.reg_write(X0+(op&31),v)
        mu.reg_write(PC,pc+4)
    for start,stop in [(sym['K60Mapped'],sym['K60Mapped']+256),
                       (a.addr['CollectPerf'],a.addr['CollectPerf']+512),
                       (a.addr['PerfTicks'],a.addr['PerfTicks']+16)]:
        for pc in range(start,stop,4):
            if unpack(a.read(pc,4),0)[0]&~31 in (0xd5384240,0xd538c000,0xd5387400,0xd5087800,0xd5087820,0xd5187400,0xd53be000,0xd53be020):
                hook(pc,sysreg)
    # Model an EL1 synchronous external abort on the precise access and run
    # the linked exception handler, returning to the fixed-up instruction.
    faults=[]
    if case in ('writefault','readfault'):
        fault_pc=sym['K60ProbeStore' if case=='writefault' else 'K60ProbeLoad']
        ctx=0x30a000
        def abort(mu,pc,size,user):
            if pc==END+28:
                assert int.from_bytes(a.read(ctx+0x300,8),'little')==fault_pc+4
                mu.reg_write(LR,faults[0])
                mu.reg_write(X0,int.from_bytes(a.read(ctx,8),'little'))
                mu.reg_write(PC,fault_pc+4)
                return
            if case=='readfault' and not writes:return
            assert a.arg(0)==AR and not faults
            faults.append(mu.reg_read(LR))
            for off,v in [(0,AR),(8,a.arg(1)),(0x300,pc),(0x318,0x96000050 if case=='writefault' else 0x96000010),(0x320,AR)]:
                a.ptr(ctx+off,v)
            mu.reg_write(LR,END+28)
            mu.reg_write(X0,0)
            mu.reg_write(X0+1,ctx)
            mu.reg_write(PC,sym['CommonCExceptionHandler'])
        hook(fault_pc,abort)
        hook(END+28,abort)
    def fw(mu,pc,size,user):
        x,y,z,last=[a.arg(i) for i in range(4)]
        ret=0
        if pc==a.addr['GetFirstGuidHob']:
            ret=0 if case=='nohob' else hob
        elif pc==END+4:
            if a.read(x,16)==guid:a.ptr(z,perf)
            elif x==a.addr['gEfiAcpiTableProtocolGuid']:a.ptr(z,tab)
            else:
                assert x==a.addr['gEfiGraphicsOutputProtocolGuid']
                a.ptr(z,gop)
        elif pc==END+8:
            assert x==tab and z==812
            t=a.read(y,z)
            assert t[:4]==b'KPRF' and t[8]==2 and not sum(t)%256 and unpack(t,4)[0]==z
            tables.append(t)
            if case=='install':ret=(1<<63)|9
        elif pc==END+12:
            assert not alloc and (x,y,z)==(0,4,4096)
            if case in ('live','pitch','switch'):
                alloc.append(DRAM)
                a.ptr(last,DRAM)
            else:ret=(1<<63)|9
        elif pc==END+16:
            assert alloc.pop()==x and y==4096 and not level
        elif pc==END+20:
            assert not level and x==16
            level.append(4)
            ret=4
        elif pc==END+24:assert level.pop()==x==4
        else:raise AssertionError(pc)
        mu.reg_write(X0,ret)
        mu.reg_write(PC,mu.reg_read(LR))
    for offset,i in [(320,4),(40,12),(48,16),(24,20),(32,24)]:
        a.ptr(bs+offset,END+i)
        hook(END+i,fw)
    a.ptr(tab,END+8)
    hook(END+8,fw)
    hook(a.addr['GetFirstGuidHob'],fw)
    if case in ('live','pitch','switch'):
        m.mem_map(DRAM,16<<20)
        if case in ('live','switch'):
            m.mem_map(FB,1<<20)
            pattern=bytes(range(256))*4096
            a.write(FB,pattern)
    def call(pc,*args):
        m.reg_write(LR,END)
        if case=='switch' and pc==a.addr['MondrianPerformance']:
            # Two counter windows plus full 8 MiB CopyMem and GOP round trip.
            m.emu_start(pc,END,count=15_000_000)
            assert m.reg_read(PC)==END
        else:
            a.run(pc,END,*args)
    for bad in [EPS+4,EPS+0x1a0,EPS+0x101,EPS+0x3000,DP+0x2b8,DP+0x808,0xae94000]:
        call(sym['K60SafeRead'],bad)
        assert a.arg(0)==0xffffffff and not reads
    call(a.addr['MondrianPerformance'])
    call(a.addr['MondrianPerformance'])
    assert len(tables)==1 and not alloc and not level
    assert a.read(perf+344,8)==bytes(8)
    t=tables[0]
    lines=[a.read(perf+8+112*j,112).decode('utf-16le').split('\0')[0] for j in range(3)]
    assert all(0<len(s)<56 for s in lines)
    print(case,hz,'|',' | '.join(lines),'reads',len(reads))
    scan=unpack(t,624,36)
    before,readback,final,action,prior=unpack(t,792,5)
    expected=case in ('switch','two','noif','readfault','mismatch','reverted')
    assert len(writes)==int(expected),(case,events)
    assert len(faults)==int(case in ('writefault','readfault'))
    if case in updates:
        print('  AR',events,'status',scan[19],'action',action)
        if case in ('switch','two','noif'):
            assert events==[('R',old),('R',old),('W',ONE),('R',ONE),('R',ONE),('R',ONE)]
            assert (before,readback,final,action,prior)==(old,ONE,ONE,5,60)
            assert scan[8]==ONE and scan[27]==60 and scan[13]==0
            if case=='noif':
                assert scan[35]==0 and scan[19]==12 and 'IF:N/A' in lines[2]
            else:
                assert scan[16]>=5 and scan[35]==60 and scan[19]==0
                assert lines[2]=='MDSS AR:ON/1 RD:60 IF:60 Hz S0'
            if case=='switch' and len(sys.argv)>1:Path(sys.argv[1]).write_bytes(t)
        elif case in ('writefault','changedar','writeprotected','clockdrop','lateversion','lateoff'):
            assert (before,readback,final,action)==(SLOW,NA,NA,2) and scan[19]==9
        elif case=='readfault':
            assert (before,readback,final,action)==(SLOW,NA,NA,3) and scan[19]==10
        elif case=='mismatch':
            assert (before,readback,final,action)==(SLOW,SLOW,NA,4) and scan[19]==10
        elif case=='reverted':
            assert (before,readback,final,action)==(SLOW,ONE,SLOW,4) and scan[19]==11
        elif case in ('badversion','badte'):assert not events and scan[19]==3
        elif case in ('cold','unsupported'):assert action==1
        else:assert events==[('R',old)] and action==0
    if case=='live':assert events==[('R',ONE)] and action==0
    if case in ('el2','vbar','nomap','wrongpa','normal','nohob','freq'):assert not reads
    if case in ('disabled','zero','ones'):assert not any(x>=EPS and x%4096 for x in reads)
    if case in ('power','panel'):assert not any(0xae00000<=x<CC for x in reads)
    if case in ('live','pitch','install','rdonly','drift'):
        assert unpack(t,48+16,4)==(1804800,1804800,1804800,0)
        assert unpack(t,240+16,4)==(1920000,2457600,2457600,1)
        assert unpack(t,432+16,4)==(2995200,2995200,2995200,0)
        assert scan[8:11]==(0x80000001,0x180064,0xfff0)
        assert abs(scan[27]-hz)<=1 and 0<scan[17]<=400000
        assert abs(scan[35]-(0 if case=='rdonly' else 90 if case=='drift' else hz))<=1
        assert scan[19]==(8 if case=='drift' else 0)
    if case in ('live','switch'):
        assert a.read(FB,len(pattern))==pattern and a.read(DRAM+8388608,65536)==bytes([90])*65536
        assert unpack(t,768,6)==(8388608,128*960,1311,1048576,16*960,1311)
    elif case=='pitch':assert unpack(t,780,3)==(0,0,0)
    if case in ('zero','ones','disabled','index','end','changed','badlut','reverse'):
        assert lines[0].count('N/A')==3
    if case in ('zero','ones','frozen','gone','stuck','nohob','freq','panel','power'):
        assert scan[27]==scan[35]==0 and scan[19]
    if case=='install':assert 'ACPI N/A' in lines[1]
    if case=='live' and hz==60:check_menu(lines)
    if case=='live':
        for esr in (0x96000010,0x96000410,0x96000007):
            ctx=0x30a000
            for offset,v in [(0,EPS),(0x300,sym['K60ProbeLoad']),(0x318,esr),(0x320,0 if esr&1024 else EPS)]:a.ptr(ctx+offset,v)
            call(sym['CommonCExceptionHandler'],0,ctx)
            assert unpack(a.read(ctx,4),0)[0]==0xffffffff
            assert struct.unpack('<Q',a.read(ctx+0x300,8))[0]==sym['K60ProbeLoad']+4
for hz in [60,90,120]:run('live',hz)
for case in 'pitch install rdonly drift disabled zero ones index end changed badlut reverse panel power gone frozen stuck nohob freq el2 vbar nomap wrongpa normal'.split():
    run(case,0 if case=='frozen' else 60)
print('PASS 27 baseline ARM64 scenarios, no writes, guarded exception recovery')
for case in updates:run(case,0 if case=='cold' else 60)
print('PASS',len(updates),'AR cases, only INTF1 ON/1 allowed, KPRF v2, simulated counters')
