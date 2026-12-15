# SPDX-License-Identifier: GPL-2.0-only
"""Load first.dll and the shipping SYS in one ARM64 address space."""
from panel import Panel,OBJ,DX,A,BUF,SM,TM,R,V,PATH,SRC,FB,SIZE,root,base,X0
from first import STATE,CRS,ZAP,SEQ
from runpy import run_path
from pathlib import Path
Queue=run_path(str(Path(__file__).with_name('queue.py')))['Queue']
UP=0x60000000
Q=base+0xf000
ATTACH,DETACH='A730PanelAttach','A730PanelDetach'

class Joined(Panel):
    limit=150000000
    drain=False
    oom=False
    def external(self,u,pc,size,ctx):
        name=self.calls[pc]
        if name=='recover':
            assert self.gpu.pool and not self.lock
            self.put(STATE+4,'I',int(self.drain))
            u.reg_write(X0,int(self.drain))
        elif (name.startswith(('Mm','KeQuery','KeStall','KeDelay')) or
              name=='ExAllocatePool2' and u.reg_read(X0+2)==0x30333741 or
              name=='ExFreePoolWithTag' and u.reg_read(X0+1)==0x30333741):
            assert not self.lock
            if self.oom and name=='ExAllocatePool2':
                u.reg_write(X0,0)
                return
            self.gpu.calls[pc]=name
            self.gpu.external(u,pc,size,ctx)
        else:super().external(u,pc,size,ctx)

    def exercise(self):
        g=self.gpu
        chk=self.check
        self.u.mem_map(UP,SIZE)
        rec=self.stubs+0x8000
        self.put(rec,'I',0xd65f03c0)
        self.calls[rec]='recover'
        self.put(Q,'4Q',STATE+40,UP,SIZE,rec)
        chk('DriverEntry',1,2)
        chk(1,1,A)
        chk(2,OBJ,R,DX,A,A+4)
        self.put(A,'I4xQQII',0,0,V,0,0)
        chk(24,OBJ,A)
        assert self.read(SM+28)==21
        self.pins.clear()
        self.put(PATH+12,'I4xI',1,254)
        self.put(A,'QIII',V,5,0,7)
        chk(25,OBJ,A)
        self.put(A,'II',0,1)
        chk(26,OBJ,A)
        self.put(STATE,'I',2)
        chk(ATTACH,OBJ,Q,ok=False)
        self.put(STATE,'I',0)
        self.put(Q+8,'Q',FB+4)
        chk(ATTACH,OBJ,Q,ok=False)
        self.put(Q+8,'Q',UP)
        chk(ATTACH,OBJ,Q)
        chk(ATTACH,OBJ,Q,ok=False)
        chk(DETACH,OBJ,STATE,ok=False)
        self.put(R,'4i',1,2,2,3)
        self.put(R+32,'6i',0,0,3,4,4,5)
        for rot in range(1,5):
            self.pins={'s':SM+512*(rot%2==0),'t':TM}
            self.put(PATH+20,'I',rot)
            self.put(A,'QIIQII',V,0,0,0,0,0)
            chk(27,OBJ,A)
            pitch=5760 if rot%2 else 12800
            self.put(BUF,'I4xQ4IQI4xQQ',0,SRC,4,pitch,1,1,R+32,1,R,0)
            locations=[]
            for x,y in [(1,2),(3,4)]:
                i,j=[(x,y),(y,3199-x),(1439-x,3199-y),(1439-y,x)][rot-1]
                locations.append(FB+j*5760+4*i)
                self.put(SRC+y*pitch+4*x,'I',rot*100+x)
            before=len(g.doorbells)
            chk(32,OBJ,BUF)
            assert len(g.doorbells)==before+2 and not g.pool
            assert [self.read(v) for v in locations]==[rot*100+1,rot*100+3]
        # 33 columns rotate to 33 scanlines, producing 32+1 rows.
        self.put(R,'4i',1,2,34,3)
        before=len(g.doorbells)
        chk(32,OBJ,BUF)
        assert len(g.doorbells)==before+3
        self.put(R,'4i',1,2,2,3)
        before=len(g.doorbells)
        for mode in ('lost','oom'):
            self.oom=mode=='oom'
            self.put(STATE,'I',2 if mode=='lost' else 0)
            self.put(SRC+25604,'I',512+int(self.oom))
            chk(32,OBJ,BUF)
            assert self.read(locations[0])==512+int(self.oom)
            self.put(STATE,'I',0)
            self.oom=False
            chk(32,OBJ,BUF)
            assert len(g.doorbells)==before and not g.pool
            chk(DETACH,OBJ,STATE+40)
            chk(ATTACH,OBJ,Q)
        g.stale='timeout'
        g.case='no-fence'
        self.put(SRC+25604,'I',777)
        if getattr(self,'immediate',False):
            self.drain=True
            chk(32,OBJ,BUF)
            assert self.read(locations[0])==777 and g.pool
        else:
            chk(32,OBJ,BUF,ok=False)
            assert g.pool and self.read(locations[0])==513
            chk(3,OBJ,ok=False)
            assert self.mapped
            self.drain=True
            chk(32,OBJ,BUF)
            assert self.read(locations[0])==777 and g.pool
        chk(32,OBJ,BUF)
        assert len(g.doorbells)==before+1
        chk(3,OBJ)
        chk(4,OBJ)
        g.active=g.hold=False
        assert not g.call('release',STATE,1)
        assert not g.pool and sorted(g.freed)==g.alloc and not self.allocated
        print(f'PASS {self.events} joined SYS checks: 4 rotations, dirty + move, 32+1 rows, loss, OOM, timeout, drain retry, CPU replay and release')

def run_joined(immediate_recover=False):
    g=Queue('ok')
    assert not g.call('start',STATE,0,base,CRS,ZAP,SEQ)
    g.ib=g
    g.active=True
    g.stale=False
    g.boot=g.wide(0x3da0000+0x20020)
    j=Joined(g)
    j.immediate=immediate_recover
    j.exercise()
run_joined(False)
run_joined(True)
