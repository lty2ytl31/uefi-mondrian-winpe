# SPDX-License-Identifier: GPL-2.0-only
"""WDK 28000 ARM64 SYS. Replace displib/Dxgkrnl and NT imports in Unicorn."""
from arm64 import Arm64,base,X0
from unicorn import UC_HOOK_CODE
from pathlib import Path
from struct import pack,unpack
import sys,pefile

if not __debug__: raise RuntimeError("assertions required")
root=Path(sys.argv[1])
DX,V,T,S,D,M,A,OBJ,PATH,SM,TM,MM,R,BUF=[base+i*4096 for i in range(14)]
FB,SRC=0xb8000000,0x50000000
SIZE=1440*3200*4
ERR=0xc0000001
class Panel(Arm64):
    def __init__(self,gpu=None):
        self.gpu=gpu
        self.device=base+0xc0000 if gpu else 123
        super().__init__(root/'K60Panel.sys',gpu.u if gpu else None)
        self.u.mem_map(FB,SIZE)
        self.u.mem_map(SRC,SIZE)
        self.fail=''
        self.trace=[]
        self.mapped=self.allocated=False
        self.count=0
        self.pins={}
        self.refs=set()
        self.modes={}
        self.events=0
        self.pa=FB
        self.length=SIZE
        self.pitch=5760
        self.format=21
        self.resource=3
        self.lock=None
        self.events_set={}
        pe=pefile.PE(str(root/'K60Panel.sys'))
        h=pe.OPTIONAL_HEADER
        assert not h.DllCharacteristics&0x8000 and h.CheckSum==pe.generate_checksum()!=0
        assert (h.Subsystem,h.MajorSubsystemVersion,h.MinorSubsystemVersion)==(1,10,0)
        print(f'PASS TSAWARE=False native 10.0 checksum={h.CheckSum:#x}')
        for line in (root/'obj/dod.map').read_text().splitlines():
            cols=line.split()
            if len(cols)>2 and cols[1] in ('DriverEntry','DxgkInitializeDisplayOnlyDriver','A730SetVidPnSourceAddress'):
                self.exports[cols[1]]=int(cols[2],16)
        reg=self.exports['DxgkInitializeDisplayOnlyDriver']
        self.calls[reg]='register'
        self.put(reg,'I',0xd65f03c0)
        self.u.hook_add(UC_HOOK_CODE,self.external,begin=reg,end=reg)
        def slots(where,entries):
            for index,name in entries.items():
                pc=self.stubs+0x4000+4*len(self.calls)
                self.calls[pc]=name
                self.put(pc,'I',0xd65f03c0)
                self.put(where+8*index,'Q',pc)
        self.put(DX+8,'Q',self.device)
        slots(DX,{3:'info',5:'map',10:'unmap',18:'query',27:'post'})
        slots(V,{1:'topo',2:'sget',3:'srelease',4:'snew',5:'sassign',
                 7:'tget',8:'trelease',9:'tnew',10:'tassign'})
        slots(T,{0:'count',5:'path',7:'support',8:'release',9:'new',10:'add',11:'remove'})
        for addr,k in ((S,'s'),(D,'t')):
            slots(addr,{3:k+'pinned',4:k+'drop',5:k+'create',6:k+'add',7:k+'pin'})
        slots(M,{4:'mcreate',5:'madd',6:'mdrop'})

    def put(self,p,fmt,*v):self.u.mem_write(p,pack('<'+fmt,*v))
    def read(self,p,n=4):return int.from_bytes(self.u.mem_read(p,n),'little')
    def external(self,u,pc,size,ctx):
        name=self.calls[pc]
        a,b,c,d,e,f,g=[u.reg_read(X0+i) for i in range(7)]
        self.trace.append(name)
        ret=0
        if name==self.fail:ret=0 if name=='ExAllocatePool2' else ERR
        elif name=='ExAcquireFastMutex':
            assert not self.lock
            self.lock=a
        elif name=='ExReleaseFastMutex':
            assert self.lock==a
            self.lock=None
        elif name=='KeInitializeEvent':self.events_set[a]=c
        elif name=='KeClearEvent':
            assert self.lock
            self.events_set[a]=0
        elif name=='KeSetEvent':
            assert self.lock
            self.events_set[a]=1
        elif name=='register':
            for i in (1,2,3,4,5,8,9,10,11,13,14,15,17,23,24,25,26,27,28,29,31,32,33,34,35):
                self.exports[i]=self.read(c+8*i,8)
                assert self.exports[i],i
        elif name=='ExAllocatePool2':
            assert not self.allocated and a==64 and b<=4096
            self.allocated=True
            u.mem_write(OBJ,bytes(b))
            ret=OBJ
        elif name=='ExFreePoolWithTag':
            assert self.allocated and not self.mapped and a==OBJ
            self.allocated=False
        elif name=='info':
            assert a==self.device
            self.put(b+32,'Q',base+0xe000 if self.resource!=-1 else 0)
            self.put(base+0xe000,'IIIHHIBBHQI',1,0,0,1,1,int(self.resource>0),max(self.resource,0),1,0,FB,self.length)
        elif name=='post':self.put(b,'IIIIQII',1440,3200,self.pitch,self.format,self.pa,7,19)
        elif name=='map':
            assert not self.mapped and b==FB and c==SIZE and not d and not e
            self.mapped=True
            self.put(g,'Q',FB)
        elif name=='unmap':
            assert self.mapped and b==FB
            self.mapped=False
        elif name=='query':
            assert a==V and b==1
            self.put(c,'Q',V)
        elif name=='topo':
            self.put(b,'Q',T)
            self.put(c,'Q',T)
        elif name=='count':self.put(b,'Q',self.count)
        elif name in ('new','path'):
            if name=='new':u.mem_write(PATH,bytes(1024))
            self.put(b,'Q',PATH)
            self.refs.add('path')
        elif name in ('release','add'):
            self.refs.remove('path')
            if name=='add':self.count=1
        elif name=='remove':
            assert b==0 and c==7
            self.count=0
            self.pins.clear()
        elif name=='support':
            self.support=self.read(b+24)
        elif name[0] in 'stm' and name not in ('memset','memcpy','memmove'):
            k,op=name[0],name[1:]
            addr={'s':S,'t':D,'m':M}[k]
            item={'s':SM,'t':TM,'m':MM}[k]
            if op in ('get','new'):
                assert a==V and b==(0 if k=='s' else 7)
                self.refs.add(k)
                self.put(c,'Q',addr)
                self.put(d,'Q',addr)
                if op=='new': self.modes[k]=[]
            elif op in ('release','assign'):self.refs.remove(k)
            elif op=='pinned':
                if k in self.pins:
                    self.refs.add(k+'mode')
                    self.put(b,'Q',self.pins[k])
                else:ret=0x401e0307
            elif op=='create':
                self.refs.add(k+'mode')
                p=item+512*len(self.modes.setdefault(k,[]))
                u.mem_write(p,bytes(512))
                self.put(p,'I',len(self.modes[k])+1)
                self.put(b,'Q',p)
            elif op in ('add','drop'):
                self.refs.remove(k+'mode')
                if op=='add':self.modes[k].append(b)
            elif op=='pin':self.pins[k]=self.modes[k][b-1]
            else:raise AssertionError(name)
        else:return super().external(u,pc,size,ctx)
        u.reg_write(X0,ret)

    def check(self,key,*args,ok=True,fail=''):
        self.fail=fail
        self.trace=[]
        status=self.call(key,*args)&0xffffffff
        self.fail=''
        assert (not status)==ok,(key,hex(status),fail,self.trace)
        assert not self.lock
        if key in (13,34,35,'A730SetVidPnSourceAddress'):assert 'ExAcquireFastMutex' not in self.trace
        assert not self.refs,(self.refs,self.trace)
        if fail:assert fail in self.trace,(fail,self.trace)
        self.events+=1
    def run(self):
        chk=self.check
        chk('DriverEntry',1,2,ok=False,fail='register')
        chk('DriverEntry',1,2)
        chk(1,1,A,ok=False,fail='ExAllocatePool2')
        chk(1,1,A)
        assert self.read(A,8)==OBJ
        args=(OBJ,R,DX,A,A+4)
        for self.resource in (-1,0,2):
            chk(2,*args)
            chk(3,OBJ)
        self.resource=3
        self.length=SIZE-1
        chk(2,*args,ok=False)
        assert 'map' not in self.trace
        self.length=SIZE
        for fault in ('info','post','map'):
            chk(2,*args,ok=False,fail=fault)
            assert not self.mapped and not self.read(A,8)
        self.pa=FB+4096*10000
        chk(2,*args,ok=False)
        self.pa=FB
        self.pitch=5756
        chk(2,*args,ok=False)
        self.pitch=5760
        self.format=23
        chk(2,*args,ok=False)
        self.format=22
        chk(2,*args)
        assert self.read(A,8)==0x100000001
        chk(2,*args,ok=False)
        chk(4,OBJ,ok=False)
        chk(8,OBJ,A,28,ok=False)
        chk(8,OBJ,A,56)
        assert self.read(A+24)==7 and not self.read(A+28)
        self.put(A,'II',1,7)
        chk(9,OBJ,A,0)
        assert self.read(A+8,1)==1
        self.put(A,'II',1,8)
        chk(9,OBJ,A,0,ok=False)
        chk(10,OBJ,7,R,ok=False)
        chk(10,OBJ,8,R,ok=False)
        chk(5,OBJ,0,A,ok=False)
        chk(15,OBJ,A,ok=False)
        chk(11,OBJ,8,1,0,ok=False)
        chk(11,OBJ,7,0,0,ok=False)
        self.put(A,'QIII',V,0,7,0)
        chk(31,OBJ,A)
        assert self.read(A+16)==1
        self.put(A+12,'I',8)
        chk(31,OBJ,A,ok=False)
        self.put(A,'I20xQI',1,BUF,4)
        chk(17,OBJ,A,ok=False)
        self.put(A+32,'I',4096)
        chk(17,OBJ,A)
        self.put(A,'I',16)
        chk(17,OBJ,A)
        assert self.read(BUF)==0
        self.put(A,'I',0xffff)
        chk(17,OBJ,A,ok=False)
        self.put(A,'I4xQQ',7,M,M)
        chk(29,OBJ,A,ok=False,fail='mcreate')
        chk(29,OBJ,A,ok=False,fail='madd')
        chk(29,OBJ,A)
        self.put(A,'I4xQQII',0,0,V,0,0)
        for err in ('query','topo','count','new','add','snew','screate','sadd','spin',
                    'sassign','tnew','tcreate','tadd','tpin','tassign'):
            chk(24,OBJ,A,fail=err,ok=False)
            assert self.count==0
        chk(24,OBJ,A)
        chk(24,OBJ,A,ok=False)
        assert self.read(SM+28)==self.format
        assert self.pins=={'s':SM,'t':TM}
        self.put(A,'QIIQII',V,0,0,0,0,0)
        chk(27,OBJ,A)
        for err in ('query','topo','count','path','sget','spinned','tget','tpinned'):
            chk(27,OBJ,A,ok=False,fail=err)
        self.count=2
        chk(23,OBJ,A)
        assert not self.read(A+8,1)
        self.count=1
        chk(23,OBJ,A)
        assert self.read(A+8,1)
        self.put(PATH+4,'I',8)
        chk(27,OBJ,A,ok=False)
        self.put(PATH+4,'I',7)
        self.put(SM+24,'I',8)
        chk(27,OBJ,A,ok=False)
        self.put(SM+24,'I',5760)
        self.put(TM+20,'I',1920)
        chk(27,OBJ,A,ok=False)
        self.put(TM+20,'I',1440)
        self.pins.clear()
        chk(27,OBJ,A,ok=False)
        self.put(PATH+12,'I4xI',254,254)
        self.put(A,'QIII',V,5,0,7)
        for fault in ('snew','screate','sadd','sassign','tnew','tcreate','tadd','tassign','support'):
            chk(25,OBJ,A,ok=False,fail=fault)
        self.put(A+8,'III',4,0,8)
        chk(25,OBJ,A,ok=False)
        self.put(A+8,'III',4,0,7)
        chk(25,OBJ,A)
        assert self.support==15+16
        self.put(A+8,'I',5)
        chk(25,OBJ,A)
        assert self.support&15==15 and len(self.modes['s'])==2
        assert [(self.read(i+8),self.read(i+12)) for i in self.modes['s']]==[(1440,3200),(3200,1440)]
        for pivot,absent in [(1,'snew'),(2,'tnew')]:
            self.put(A+8,'I',pivot)
            chk(25,OBJ,A)
            assert absent not in self.trace
        for rot in (1,2,3,4):
            self.put(PATH+20,'I',rot)
            self.put(A+8,'I',5)
            chk(25,OBJ,A)
            assert len(self.modes['s'])==1
            assert self.read(SM+8)==(3200 if rot%2==0 else 1440)
        self.put(PATH+20,'I',254)
        chk(25,OBJ,A)
        self.pins={'s':SM+512}
        chk(25,OBJ,A)
        assert self.support&15==10 and 'snew' not in self.trace
        self.put(A,'II',1,1)
        chk(26,OBJ,A,ok=False)
        self.put(A,'II',0,1)
        chk(26,OBJ,A)
        self.put(R,'4i',1,2,2,3)
        self.put(A,'QIIQII',V,0,0,0,0,0)
        self.put(PATH+12,'I',1)
        for rot,(x,y) in enumerate([(1,2),(2,3198),(1438,3197),(1437,1)],1):
            landscape=rot%2==0
            self.pins={'s':SM+512*landscape,'t':TM}
            self.put(PATH+20,'I',rot)
            chk(27,OBJ,A)
            chk(28,OBJ,PATH)
            self.put(PATH+20,'I',rot%4+1)
            chk(27,OBJ,A,ok=False)
            chk(28,OBJ,PATH,ok=False)
            pitch=12800 if landscape else 5760
            self.put(SRC+2*pitch+4,'I',0xabcdef00+rot)
            self.put(BUF,'I4xQ4IQI4xQQ',0,SRC,4,pitch,1,0,0,1,R,0)
            chk(32,OBJ,BUF)
            assert self.read(FB+y*5760+4*x)==0xabcdef00+rot
        self.put(A,'IIQQ',0,0,FB,0)
        chk('A730SetVidPnSourceAddress',OBJ,A)
        self.put(A+8,'Q',FB+4096)
        chk('A730SetVidPnSourceAddress',OBJ,A,ok=False)
        chk(11,OBJ,7,4,0)
        self.put(SRC+25604,'I',123)
        chk(32,OBJ,BUF)
        assert self.read(FB+5760+4*1437)==0xabcdef04
        chk(11,OBJ,7,1,0)
        chk(32,OBJ,BUF)
        assert self.read(FB+5760+4*1437)==123
        self.put(A,'QIIQII',V,0xfffffffd,0,0,0,0)
        self.put(PATH+20,'I',4)
        chk(27,OBJ,A)
        self.put(A+24,'I',3)
        chk(27,OBJ,A)
        self.put(SRC+25604,'I',234)
        chk(32,OBJ,BUF)
        assert self.read(FB+5760+4*1437)==123
        self.put(A+24,'I',0)
        self.count=0
        chk(27,OBJ,A)
        chk(28,OBJ,PATH,ok=False)
        self.count=1
        chk(27,OBJ,A)
        chk(11,OBJ,0xffffffff,4,0)
        chk(32,OBJ,BUF)
        assert self.read(FB+5760+4*1437)==123
        chk(11,OBJ,0xffffffff,1,0)
        chk(32,OBJ,BUF)
        assert self.read(FB+5760+4*1437)==234
        chk(34,OBJ,8,A,A+8,A+12,A+16,ok=False)
        chk(34,OBJ,7,A,A+8,A+12,A+16)
        assert self.read(A+8)==1440 and self.read(A+12)==3200
        self.call(35,OBJ,SRC+25604,1,1,4,0,0)
        assert self.read(FB)==234
        self.call(13,OBJ)
        self.put(SRC+25604,'I',345)
        chk(32,OBJ,BUF)
        assert self.read(FB+5760+4*1437)==234
        chk(33,OBJ,8,A,ok=False)
        chk(33,OBJ,7,A,ok=False,fail='unmap')
        assert self.mapped
        chk(33,OBJ,7,A)
        assert self.read(A+16,8)==FB and not self.mapped
        chk(32,OBJ,BUF,ok=False)
        chk(2,*args)
        chk(3,OBJ)
        chk(4,OBJ)
        assert not self.allocated and not self.mapped
        print(f'PASS {self.events} ARM64 DDI status checks, 4 rotated pixel checks, no outstanding model references')

if __name__=='__main__':Panel().run()
