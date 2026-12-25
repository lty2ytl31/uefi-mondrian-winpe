"""Run the linked, unmodified ARM64 event loop AND renderer, with mock UEFI protocols."""
from pathlib import Path
import runpy,sys,struct
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_X30 as LR, UC_ARM64_REG_X0 as X0
c=Path(sys.argv[1])/'checks'
emu=runpy.run_path('scripts/test-winpe-ddr16.py')
Arm,END=emu['Arm'],emu['END']
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
labels=['Windows Boot Manager','Fastboot','Restart','Power off']
err=0x8000000000000007
def exercise(name,profile,events,want,failed=(),unavailable=(),pages=None,hot=False):
    a=Arm(next(root.rglob('DEBUG/BootManagerMenuApp.dll')))
    u=a.uc
    st,bs,gop,perf,menu,mode,info,label,con,out,options,host=range(0x301000,0x30d000,4096)
    canvas=0x2000000
    u.mem_map(canvas,1440*3200*4)
    for k,val in dict(gST=st,gBS=bs,mK60Canvas=canvas).items():a.ptr(a.addr[k],val)
    for k,v in [('Width',1440),('Height',3200)]:a.write(a.addr['mK60Canvas'+k],struct.pack('<I',v))
    for off,val in [(st+48,con),(st+64,out),(con+16,0x800),(gop+24,mode),(mode+8,info),
                    (menu+8,4),(menu+16,menu+256),(perf+896,0x350000)]:
        a.ptr(off,val)
    a.write(info+4,struct.pack('<II',1440,3200))
    for i,s in enumerate(labels):
        a.write(menu+256+i*2,struct.pack('<H',i+1))
        a.write(label+128*i,(s+chr(0)).encode('utf-16le'))
        a.ptr(options+88*i,10+i)
        a.ptr(options+88*i+16,label+128*i)
    data=(c/f'inventory-{profile}.bin').read_bytes()
    a.write(0x350000,data)
    signals=list(events)
    boots=[];blits=[];frames=[];armed={};closed=[];created=[];actions=[];draws=[]
    def read(p):return int.from_bytes(a.read(p,8),'little')
    def link(pc,fn):
        def stub(mu,ip,size,unused):
            result=fn()
            mu.reg_write(X0,0 if result is None else result)
            mu.reg_write(PC,mu.reg_read(LR))
        u.hook_add(uc.UC_HOOK_CODE,stub,begin=pc,end=pc)
    def protocol(where,fn):
        pc=END+4+4*len(interfaces)
        interfaces.append(pc)
        a.ptr(where,pc);link(pc,fn)
    interfaces=[]
    def frame(mu,pc,size,unused):
        draws.append(read(a.arg(0)+32))
    u.hook_add(uc.UC_HOOK_CODE,frame,begin=a.addr['DrawBootPopupMenu'],end=a.addr['DrawBootPopupMenu'])
    def lookup():
        if a.arg(0)==a.addr['mK60PerfGuid']:a.ptr(a.arg(2),perf)
        elif len(draws) in unavailable:return err
        else:a.ptr(a.arg(2),gop)
    def handle():
        if len(draws) in unavailable:return err
        a.ptr(a.arg(2),gop)
    def blit():
        assert (a.arg(0),a.arg(1),a.arg(2),a.arg(7))==(gop,canvas,2,1440)
        pg=read(a.addr['mInventoryPage'])
        cnt=read(a.addr['mInventoryPages'])
        y=(554+12+44*(6+(16 if cnt==8 else 6))) if cnt else 546
        highlighted=[j for j in range(4) if a.read(canvas+((y+90+280*j)*1440+1240)*4,4)==bytes((216,78,29,0))]
        assert highlighted==[draws[-1]],(name,draws,highlighted,y)
        blits.append((pg,cnt,draws[-1]))
        if len(draws) in failed:return err
        frames.append(blits[-1])
    def create():
        assert a.arg(0)==0x80000000
        created.append(0x900+len(created))
        a.ptr(a.arg(4),created[-1])
    def timer():
        ticks=a.arg(2)
        assert (a.arg(1),ticks) in [(2,50000000),(1,5000000)]
        armed[a.arg(0)]=ticks
    def close():
        closed.append(armed.pop(a.arg(0)))
    def wait():
        assert signals,(name,actions,draws)
        ev=[read(a.arg(1)+8*i) for i in range(a.arg(0))]
        assert ev[0]==0x800 and set(ev[1:])==set(armed)
        e=signals.pop(0);actions.append(e)
        if len(actions)>1 and any(z in 'UDPE' for z in actions[:-1]):assert 50000000 not in armed.values()
        if e in 'TX':
            tick=50000000 if e=='T' else 5000000
            index=ev.index(next(k for k,v in armed.items() if v==tick))
        else:index=0
        a.ptr(a.arg(2),index)
    def key():
        a.write(a.arg(1),struct.pack('<HH',*dict(U=(1,0),D=(2,0),P=(0,13),E=(23,0))[actions[-1]]))
    def boot():
        opt=(a.arg(0)-options)//88
        assert frames and (actions[-1]=='T' and opt==0 or
            actions[-1]=='P' and frames[-1][1]<=1 and frames[-1][2]==opt)
        boots.append((len(actions),opt))
    for off,fn in [(bs+80,create),(bs+88,timer),(bs+96,wait),(bs+112,close),(bs+152,handle),
                   (bs+320,lookup),(gop+16,blit),(con+8,key),(out+48,lambda:0),(host+8,lambda:1)]:
        protocol(off,fn)
    for n in ('FreePool','BdsSetConsoleMode','EfiBootManagerFreeLoadOptions','HiiRemovePackages','IgnoreBootOption','RefreshK60BootMenu'):
        link(a.addr[n],lambda:0)
    link(a.addr['HiiGetString'],lambda:0 if name=='failed-label' and len(draws)==2 else label+128*(a.arg(1)-1))
    link(a.addr['BootMenuOption'],boot)
    for i,val in enumerate([1,options,4,menu,host if hot else 0,1,10]):u.reg_write(X0+i,val)
    try:u.emu_start(a.addr['RunK60MenuLoop'],END,timeout=30000000)
    except Exception:
        print('failed',name,hex(u.reg_read(PC)),actions,draws,blits,armed,closed);raise
    assert u.reg_read(PC)==END and not signals and not armed and boots==want,(name,boots,frames)
    assert closed.count(50000000)==(0 if 1 in (*failed,*unavailable) else 1)
    assert closed.count(5000000)==int(hot)
    if pages is not None:assert [pg for pg,n,sel in frames if n>1]==pages,(name,frames)
    print('PASS M2',name,events,'attempts',draws,'shown',frames,'boot',boots,'timers',closed)
exercise('default','dense','TE',[(1,0)])
exercise('wrap-and-exit','dense','UDDPDPE',[(6,1)],pages=[0,7,0,1])
exercise('power-menu','dense','PPE',[(2,0)],pages=[0])
exercise('one-page','real','UPE',[(2,3)])
exercise('failed-page','dense','DPPPE',[(4,0)],failed=[2],pages=[0,0])
exercise('failed-mode','dense','PPPPE',[(4,0)],failed=[2],pages=[0,0])
exercise('failed-selection','real','DPPE',[(3,0)],failed=[2])
exercise('missing-gop','real','DPPE',[(3,0)],unavailable=[2])
exercise('failed-initial','dense','PPPE',[(3,0)],failed=[1],pages=[0])
exercise('persistent-failure','real','DPPPUEE',[],failed=[2,3,4,5,6])
exercise('failed-refresh','real','XPPE',[(3,0)],failed=[2],hot=True)
exercise('failed-after-return','real','PPPE',[(1,0),(3,0)],failed=[2])
exercise('failed-label','real','DPPE',[(3,0)])
