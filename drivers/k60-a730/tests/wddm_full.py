# SPDX-License-Identifier: GPL-2.0-only
"""ARM64 Unicorn verification of full WDDM 2.0 render + memory + display miniport K60Wddm.sys."""
from arm64 import Arm64, base, X0
from unicorn import UC_HOOK_CODE
from pathlib import Path
from struct import pack, unpack
import pefile
import sys

if not __debug__:
    raise RuntimeError('assertions required')

root = Path(sys.argv[1])
DX, V, T, S, D, M, A, PATH, SM, TM, MM, R, BUF, DMA, POOL_BASE = [base + i * 4096 for i in range(15)]
FB = 0xb8000000
SIZE = 1440 * 3200 * 4
ERR = 0xc0000001
K60_ALLOC_MAGIC = 0x4130364b
K60_CMD_MAGIC = 0x4330364b

SLOTS = {
    'setRoot': 728, 'rootSize': 736, 'mapHost': 744, 'unmapHost': 752,
    'createProcess': 768, 'destroyProcess': 776,
    'add': 8, 'start': 16, 'stop': 24, 'remove': 32, 'dpc': 56,
    'qai': 136, 'createDev': 144, 'createAlloc': 152, 'destroyAlloc': 160,
    'descAlloc': 168, 'stdAlloc': 176, 'patch': 200, 'submit': 208,
    'preempt': 216, 'paging': 224, 'resetTdr': 256, 'restartTdr': 264,
    'dbgInfo': 280, 'curFence': 288, 'recVidPn': 304, 'setAddr': 320,
    'commitVidPn': 336, 'scanLine': 368, 'ctrlIrq': 384, 'destroyDev': 400,
    'openAlloc': 408, 'closeAlloc': 416, 'render': 424, 'present': 432,
    'createCtx': 464, 'destroyCtx': 472,
}

class WddmFull(Arm64):
    def __init__(self):
        pe = pefile.PE(str(root / 'K60Wddm.sys'))
        oh = pe.OPTIONAL_HEADER
        assert pe.FILE_HEADER.Machine == 0xaa64
        assert (oh.Subsystem, oh.MajorSubsystemVersion, oh.MinorSubsystemVersion) == (1, 10, 0)
        assert not (oh.DllCharacteristics & 0x8000), 'TSAWARE must be False'
        assert oh.CheckSum == pe.generate_checksum() != 0
        self.checksum = oh.CheckSum
        super().__init__(root / 'K60Wddm.sys')
        self.u.mem_map(FB, SIZE)
        self.u.mem_map(0x40000000, 0x400000)  # simulated nonpaged pool
        self.pool_next = 0x40000000
        self.pool_live = {}
        self.fail = ''
        self.fail_on_alloc = 0
        self.alloc_calls = 0
        self.trace = []
        self.mapped = False
        self.lock = None
        self.events_set = {}
        self.interrupts = []
        self.dpc_queued = 0
        self.dpc_notified = 0
        self.count = 0
        self.pins = {}
        self.refs = set()
        self.modes = {}
        self.checks = 0
        for line in (root / 'obj/wddm_full.map').read_text().splitlines():
            cols = line.split()
            if len(cols) > 2 and cols[1] in ('DriverEntry', 'DxgkInitialize'):
                self.exports[cols[1]] = int(cols[2], 16)
        reg = self.exports['DxgkInitialize']
        self.calls[reg] = 'register'
        self.put(reg, 'I', 0xd65f03c0)
        self.u.hook_add(UC_HOOK_CODE, self.external, begin=reg, end=reg)

        def slots(where, entries):
            for index, name in entries.items():
                pc = self.stubs + 0x4000 + 4 * len(self.calls)
                self.calls[pc] = name
                self.put(pc, 'I', 0xd65f03c0)
                self.put(where + 8 * index, 'Q', pc)

        self.put(DX + 8, 'Q', 777)  # DeviceHandle
        slots(DX, {3: 'info', 5: 'map', 6: 'queueDpc', 10: 'unmap', 16: 'notifyIrq', 17: 'notifyDpc', 18: 'query', 27: 'post'})
        slots(V, {1: 'topo', 2: 'sget', 3: 'srelease', 4: 'snew', 5: 'sassign', 7: 'tget', 8: 'trelease', 9: 'tnew', 10: 'tassign'})
        slots(T, {0: 'count', 5: 'path', 7: 'support', 8: 'release', 9: 'new', 10: 'add', 11: 'remove'})
        for addr, k in ((S, 's'), (D, 't')):
            slots(addr, {3: k + 'pinned', 4: k + 'drop', 5: k + 'create', 6: k + 'add', 7: k + 'pin'})
        slots(M, {4: 'mcreate', 5: 'madd', 6: 'mdrop'})

    def put(self, p, fmt, *v): self.u.mem_write(p, pack('<' + fmt, *v))
    def read(self, p, n=4): return int.from_bytes(self.u.mem_read(p, n), 'little')

    def external(self, u, pc, size, ctx):
        name = self.calls[pc]
        a, b, c, d, e, f, g = [u.reg_read(X0 + i) for i in range(7)]
        self.trace.append(name)
        ret = 0
        if name == self.fail:
            ret = 0 if name == 'ExAllocatePool2' else ERR
        elif name == 'register':
            assert self.read(c) == 0x5023
            for k, off in SLOTS.items():
                fn = self.read(c + off, 8)
                assert fn, f'missing DDI slot {k}'
                self.exports[k] = fn
        elif name == 'ExAllocatePool2':
            self.alloc_calls += 1
            if self.fail_on_alloc and self.alloc_calls == self.fail_on_alloc:
                ret = 0
            else:
                sz = (b + 63) & ~63
                ptr = self.pool_next
                self.pool_next += sz
                u.mem_write(ptr, bytes(sz))
                self.pool_live[ptr] = (b, c)
                ret = ptr
        elif name == 'ExFreePoolWithTag':
            assert a in self.pool_live and self.pool_live[a][1] == b, (hex(a), hex(b))
            del self.pool_live[a]
        elif name == 'ExAcquireFastMutex':
            assert not self.lock; self.lock = a
        elif name == 'ExReleaseFastMutex':
            assert self.lock == a; self.lock = None
        elif name == 'KeInitializeEvent': self.events_set[a] = c
        elif name == 'KeClearEvent': assert self.lock; self.events_set[a] = 0
        elif name == 'KeSetEvent': assert self.lock; self.events_set[a] = 1
        elif name == 'info':
            assert a == 777
            self.put(b + 32, 'Q', 0)  # no assigned mem resources -> GOP window check
        elif name == 'post':
            self.put(b, 'IIIIQII', 1440, 3200, 5760, 21, FB, 7, 1)
        elif name == 'map':
            assert not self.mapped and b == FB and c == SIZE
            self.put(g, 'Q', FB)
            self.mapped = True
        elif name == 'unmap':
            assert self.mapped and b == FB
            self.mapped = False
        elif name == 'notifyIrq':
            assert a == 777
            itype, f0, f1, f2 = unpack('<I4x3I', u.mem_read(b, 20))
            self.interrupts.append((itype, f0, f1, f2))
        elif name == 'queueDpc':
            assert a == 777; self.dpc_queued += 1; ret = 1
        elif name == 'notifyDpc':
            assert a == 777; self.dpc_notified += 1
        elif name == 'query': self.put(c, 'Q', V)
        elif name == 'topo': self.put(b, 'Q', T); self.put(c, 'Q', T)
        elif name == 'count': self.put(b, 'Q', self.count)
        elif name in ('new', 'path'):
            if name == 'new': u.mem_write(PATH, bytes(1024))
            self.put(b, 'Q', PATH); self.refs.add('path')
        elif name in ('release', 'add'):
            self.refs.remove('path')
            if name == 'add': self.count = 1
        elif name == 'remove': self.count = 0; self.pins.clear()
        elif name == 'support': pass
        elif name[0] in 'stm' and name not in ('memset', 'memcpy', 'memmove'):
            k, op = name[0], name[1:]
            addr = {'s': S, 't': D, 'm': M}[k]
            item = {'s': SM, 't': TM, 'm': MM}[k]
            if op in ('get', 'new'):
                self.refs.add(k); self.put(c, 'Q', addr); self.put(d, 'Q', addr)
                if op == 'new': self.modes[k] = []
            elif op in ('release', 'assign'): self.refs.remove(k)
            elif op == 'pinned':
                if k in self.pins: self.refs.add(k + 'mode'); self.put(b, 'Q', self.pins[k])
                else: ret = 0x401e0307
            elif op == 'create':
                self.refs.add(k + 'mode')
                p = item + 512 * len(self.modes.setdefault(k, []))
                u.mem_write(p, bytes(512)); self.put(p, 'I', len(self.modes[k]) + 1); self.put(b, 'Q', p)
            elif op in ('add', 'drop'):
                self.refs.remove(k + 'mode')
                if op == 'add': self.modes[k].append(b)
            elif op == 'pin': self.pins[k] = self.modes[k][b - 1]
            else: raise AssertionError(name)
        else:
            return super().external(u, pc, size, ctx)
        u.reg_write(X0, ret)

    def chk(self, key, *args, ok=True, fail=''):
        self.fail = fail
        self.trace = []
        st = self.call(key, *args) & 0xffffffff
        self.fail = ''
        assert (st == 0) == ok, (key, hex(st), fail, self.trace)
        assert not self.lock and not self.refs
        self.checks += 1
        return st

    def run(self):
        # 1. Registration + AddDevice + StartDevice
        self.chk('DriverEntry', 1, 2, ok=False, fail='register')
        self.chk('DriverEntry', 1, 2)
        self.chk('add', 1, A)
        obj = self.read(A, 8)
        self.chk('start', obj, R, DX, A, A + 4)
        assert self.read(A) == 1 and self.read(A + 4) == 1 and self.mapped

        # 2. QueryAdapterInfo: DRIVERCAPS, QUERYSEGMENT3 (2-pass), GPUVERSION, EXTENSION
        def qai(qtype, out_addr, out_sz, ok=True):
            self.put(A, 'I4xQI4xQII', qtype, 0, 0, out_addr, out_sz, 0)
            self.chk('qai', obj, A, ok=ok)
        qai(1, BUF, 584)  # DXGKQAITYPE_DRIVERCAPS
        assert self.read(BUF, 8) == 0xfffffffff  # HighestAcceptableAddress
        self.put(BUF, 'I4xQIII', 0, 0, 0, 0, 0)
        qai(5, BUF, 32)
        assert self.read(BUF) == 2
        self.put(BUF, 'I4xQIII', 2, BUF + 64, 0, 0, 0)
        qai(5, BUF, 32)
        assert self.read(BUF + 64) & 0x55 == 0x55  # Aperture|CpuVisible|CacheCoherent|PopulatedFromSystemMemory
        assert self.read(BUF + 64 + 24, 8) == 1024**3
        assert self.read(BUF + 64 + 72 + 8, 8) == FB
        assert self.read(BUF + 64 + 72 + 24, 8) == 40 * 1024 * 1024
        qai(27, BUF, 128)  # DXGKQAITYPE_GPUVERSION
        arch = bytes(self.u.mem_read(BUF + 64, 64)).decode('utf-16-le').rstrip('\0')
        assert arch == 'Qualcomm Adreno 730', arch
        qai(16, BUF, 64)   # DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION
        qai(999, BUF, 64, ok=False)

        qai(0, BUF, 19, ok=False)
        qai(0, BUF, 20)
        assert unpack('<5I', self.u.mem_read(BUF,20)) == (0x5730364b,0x5023,36,4096,3)
        def query(kind, value, length, ok=True):
            self.put(R,'I',value)
            self.put(A,'I4xQI4xQII',kind,R,4,BUF,length,0)
            self.chk('qai',obj,A,ok=ok)
        query(13,1,24,False)
        query(13,0,23,False)
        query(13,0,24)
        assert unpack('<6I',self.u.mem_read(BUF,24))==(35,2,36,0,3,0)
        for level,bits in enumerate([9,9,6]):
            query(14,level,20)
            assert unpack('<5I',self.u.mem_read(BUF,20))==(bits,0,0,4096,4096)
        query(14,3,20,False)
        query(14,65536,20,False)
        self.put(A,'QQIIQ',123,0,0,0,0)
        self.chk('createProcess',obj,A,fail='ExAllocatePool2',ok=False)
        self.chk('createProcess',obj,A)
        proc=self.read(A+8,8)
        assert proc
        self.chk('createProcess',obj,A,ok=False)
        self.put(A,'QQIIQ',124,0,0,0,0)
        self.chk('createProcess',obj,A)
        other=self.read(A+8,8)
        assert other and other!=proc
        self.put(A,'II',65,0)
        assert not self.call('rootSize',obj,A)
        self.put(A,'II',1,0)
        assert self.call('rootSize',obj,A)==4096 and self.read(A)==64
        self.put(R,'IIQQ',2,2,33,45)
        self.put(A,'QHH4xQQQ',0,1,0,2,R,R+8)
        self.chk('mapHost',obj,A,ok=False)
        self.put(R+4,'I',4)
        self.chk('mapHost',obj,A)
        self.chk('mapHost',obj,A,ok=False)
        self.put(A,'QQHH',2,R,1,0)
        self.put(R+4,'I',5)
        self.chk('unmapHost',obj,A,ok=False)
        self.put(R+4,'I',4)
        self.chk('unmapHost',obj,A)
        self.chk('unmapHost',obj,A,ok=False)

        # 3. GetStandardAllocationDriverData (SharedPrimary, Shadow, Staging, GDI)
        self.put(R, 'IIIIII', 1440, 3200, 21, 60, 1, 0)  # SHAREDPRIMARYSURFACEDATA
        self.put(A, 'I4xQQI4xQI', 1, R, BUF, 32, 0, 0)
        self.chk('stdAlloc', obj, A)
        assert self.read(A + 24) == 32 and self.read(BUF) == K60_ALLOC_MAGIC and self.read(BUF + 24) == 1
        self.put(R, 'IIII', 640, 480, 21, 0)
        self.put(A, 'I4xQQI4xQI', 2, R, 0, 0, 0, 0)  # Shadow size query
        self.chk('stdAlloc', obj, A)
        assert self.read(R + 12) == 640 * 4

        # 4. CreateAllocation (primary + resource + OOM rollback) & DescribeAllocation
        self.u.mem_write(R, bytes(256))
        self.put(R, 'QI', BUF, 32)  # AllocationInfo[0] private data = primary desc
        self.put(A, 'QIIQQI', 0, 0, 1, R, 0, 0)
        self.chk('createAlloc', obj, A)
        primary_alloc = self.read(R + 56, 8)
        assert primary_alloc and self.read(R + 12) == 4096 and self.read(R + 16, 8) == SIZE
        assert (self.read(R + 36) & 0x1f) == 2  # PreferredSegment.SegmentId0 == GOP
        self.put(A, 'QIIIIIII', primary_alloc, 0, 0, 0, 0, 0, 0, 0)
        self.chk('descAlloc', obj, A)
        assert (self.read(A + 8), self.read(A + 12), self.read(A + 16)) == (1440, 3200, 21)

        # OOM rollback test on 2-allocation resource
        live_before = len(self.pool_live)
        self.u.mem_write(R, bytes(256))
        self.put(A, 'QIIQQI', 0, 0, 2, R, 0, 1)  # Flags.Resource=1
        self.fail_on_alloc = self.alloc_calls + 3  # fail on 2nd alloc after resource + 1st alloc
        self.chk('createAlloc', obj, A, ok=False)
        self.fail_on_alloc = 0
        assert len(self.pool_live) == live_before

        # Create normal non-primary allocation
        self.u.mem_write(R, bytes(256))
        self.put(A, 'QIIQQI', 0, 0, 1, R, 0, 1)
        self.chk('createAlloc', obj, A)
        norm_alloc = self.read(R + 56, 8)
        res_handle = self.read(A + 24, 8)
        assert norm_alloc and res_handle

        # 5. CreateDevice, OpenAllocation, CloseAllocation, CreateContext (Node 0 & 1, reject 2)
        self.put(A, 'QIIQQ', 0, 0, 0, 0, proc)
        self.chk('createDev', obj, A)
        dev = self.read(A, 8)
        assert dev
        self.put(R, 'I4xQI4xQ', 0x101, 0, 0, 0)
        self.put(A, 'I4xQQI', 1, R, 0, 0)
        self.chk('openAlloc', dev, A)
        opened = self.read(R + 24, 8)
        assert opened
        self.chk('destroyDev', dev, ok=False)  # busy while open alloc exists
        self.put(R, 'Q', opened)
        self.put(A, 'I4xQ', 1, R)
        self.chk('closeAlloc', dev, A)

        self.u.mem_write(A, bytes(128))
        self.put(A + 8, 'I', 2)  # invalid NodeOrdinal
        self.chk('createCtx', dev, A, ok=False)
        self.put(A + 8, 'I', 0)  # Node 0 (3D)
        self.chk('createCtx', dev, A)
        ctx0 = self.read(A, 8)
        assert ctx0 and self.read(A + 36) == 65536
        self.u.mem_write(A, bytes(128))
        self.put(A + 8, 'I', 1)  # Node 1 (Copy)
        self.chk('createCtx', dev, A)
        ctx1 = self.read(A, 8)
        assert ctx1

        self.chk('destroyProcess',obj,proc,ok=False)
        rootpa=0x123450000
        self.put(A,'QIIQI',ctx0,0,0,rootpa,64)
        self.call('setRoot',obj,A)
        self.put(A+16,'Q',rootpa+1)
        self.call('setRoot',obj,A)
        def paging(op,size):
            self.u.mem_write(A,bytes(192))
            self.put(A,'QI',DMA,size)
            self.put(A+28,'I',op)
        paging(12,56)
        self.put(A+40,'IIQQQQ',0,0,rootpa,proc,0,0xfffffffff)
        self.chk('paging',obj,A)
        assert self.read(DMA+4)==8 and self.read(DMA+16,8)==rootpa
        assert unpack('<6I',self.u.mem_read(DMA+32,24))==(0x618,0,0x7f0,0xffffffff,0x7f4,1)
        assert self.read(A,8)==DMA+56 and not self.read(A+8)
        self.put(A,'QI',DMA,56)
        self.put(A+56,'Q',other)
        self.chk('paging',obj,A,ok=False)
        self.chk('destroyProcess',obj,other)
        self.put(A+56,'Q',proc)
        self.put(A+48,'Q',rootpa+4096)
        self.chk('paging',obj,A,ok=False)
        paging(11,63)
        self.put(A+56,'IIQQII',0,0,rootpa,R,510,2)
        self.put(A+112,'QI',proc,2)
        self.put(R,'4Q',25,0x12345,0,0)
        before=bytes(self.u.mem_read(DMA,64))
        self.chk('paging',obj,A,ok=False)
        self.put(A+8,'I',64)
        self.put(A+80,'I',511)
        self.chk('paging',obj,A,ok=False)
        self.put(A+80,'I',510)
        self.put(R+16,'Q',1025)
        self.chk('paging',obj,A,ok=False)
        assert self.read(A,8)==DMA and self.u.mem_read(DMA,64)==before
        self.put(R+16,'Q',0)
        self.chk('paging',obj,A)
        assert self.read(A,8)==DMA+64 and self.read(DMA+4)==7
        assert unpack('<IIIQQI',self.u.mem_read(DMA+32,32))==(
            0x703d8006,0x23450ff0,1,(3<<53)|0x12345fc3,0,0x70268000)
        # A repeated non-leaf descriptor must fit in the 64-entry root.
        self.put(A,'QI',DMA,64)
        self.put(A+40,'I',2)
        self.put(A+80,'II4xI',63,2,1)
        self.put(R,'QQ',1,0x1234)
        self.chk('paging',obj,A,ok=False)
        self.put(A+80,'I',62)
        self.chk('paging',obj,A)
        assert unpack('<2Q',self.u.mem_read(DMA+44,16))==(0x1234003,)*2
        self.put(A,'QIIQI',ctx0,0,0,0,0)
        self.call('setRoot',obj,A)
        paging(12,56)
        self.put(A+40,'IIQQQQ',0,0,rootpa,proc,0,4095)
        self.chk('paging',obj,A,ok=False)
        print('PASS GpuVA 36-bit, 3 levels, process/root, host aperture rollback, PM4 PTE and TLB packets')

        # 6. BuildPagingBuffer (MAP, UNMAP, TRANSFER, FILL + insufficient buffer)
        for op in (0, 1, 2, 3):  # TRANSFER=0, FILL=1, DISCARD=2(notsup), ... check enum
            pass
        for op, expected in ((0, 3), (1, 4), (5, 1), (6, 2)):  # TRANSFER=0, FILL=1, MAP_AP=5, UNMAP_AP=6
            self.u.mem_write(A, bytes(128))
            self.put(A, 'QI', DMA, 4096)
            self.put(A + 28, 'I', op)
            self.chk('paging', obj, A)
            assert self.read(DMA) == K60_CMD_MAGIC and self.read(DMA + 4) == expected
            assert self.read(A, 8) == DMA + 32 and self.read(A + 8) == 4096 - 32
        self.put(A, 'QI', DMA, 8)
        self.put(A + 28, 'I', 0)
        self.chk('paging', obj, A, ok=False)

        # 7. Render, Present, Patch, SubmitCommand, PreemptCommand, QueryCurrentFence, TDR
        self.u.mem_write(A, bytes(128))
        self.put(A + 8, 'I4xQI', 256, DMA, 4096)
        self.chk('render', ctx0, A)
        assert self.read(DMA) == K60_CMD_MAGIC and self.read(DMA + 4) == 5
        self.u.mem_write(A, bytes(128))
        self.put(A, 'QI', DMA, 4096)
        self.put(A + 92, 'I', 3)
        self.chk('present', ctx1, A)
        assert self.read(DMA) == K60_CMD_MAGIC and self.read(DMA + 4) == 6
        self.u.mem_write(A, bytes(128))
        self.chk('patch', obj, A)

        self.u.mem_write(A, bytes(128))
        self.put(A + 60, 'I', 10)  # SubmissionFenceId=10
        self.put(A + 88, 'I', 0)   # Node 0
        self.chk('submit', obj, A)
        self.put(A + 60, 'I', 11)  # SubmissionFenceId=11
        self.put(A + 88, 'I', 1)   # Node 1
        self.chk('submit', obj, A)
        assert self.interrupts[-2:] == [(1, 10, 0, 0), (1, 11, 1, 0)] and self.dpc_queued == 2
        self.call('dpc', obj)
        assert self.dpc_notified == 1
        self.put(A, 'I', 0)
        self.chk('curFence', obj, A)
        assert self.read(A) == 11

        self.put(A, 'IIII', 99, 0, 0, 0)
        self.chk('preempt', obj, A)
        assert self.interrupts[-1] == (2, 99, 10, 0)

        # TDR reset -> submit blocked -> CollectDbgInfo -> restart -> submit succeeds
        self.chk('resetTdr', obj)
        self.u.mem_write(A, bytes(128))
        self.put(A + 60, 'I', 12)
        self.chk('submit', obj, A, ok=False)
        self.put(A, 'I4xQI', 1, BUF, 64)
        self.chk('dbgInfo', obj, A)
        assert unpack('<4I', self.u.mem_read(BUF, 16)) == (0x5730364b, 1, 10, 11)
        self.chk('restartTdr', obj)
        self.u.mem_write(A, bytes(128))
        self.put(A + 60, 'I', 12)
        self.chk('submit', obj, A)

        # 8. VidPN + formal DxgkDdiSetVidPnSourceAddress + VSync/ScanLine
        self.put(A, 'I4xQQII', 0, 0, V, 0, 0)
        self.chk('recVidPn', obj, A)
        self.put(A, 'QIIQII', V, 0, 0, 0, 0, 0)
        self.chk('commitVidPn', obj, A)
        # Primary allocation flip on Segment 2 (GOP)
        self.put(A, 'IIQQQ', 0, 2, FB, primary_alloc, 0)
        self.chk('setAddr', obj, A)
        # Non-primary allocation rejected
        self.put(A, 'IIQQQ', 0, 1, 0x1000, norm_alloc, 0)
        self.chk('setAddr', obj, A, ok=False)
        # GOP fallback (hAllocation=NULL)
        self.put(A, 'IIQQQ', 0, 0, FB, 0, 0)
        self.chk('setAddr', obj, A)
        # Bad address rejected
        self.put(A, 'IIQQQ', 0, 0, FB + 4096, 0, 0)
        self.chk('setAddr', obj, A, ok=False)
        self.chk('ctrlIrq', obj, 3, 1)  # DXGK_INTERRUPT_CRTC_VSYNC
        self.put(A, 'III', 7, 0, 0)
        self.chk('scanLine', obj, A)
        assert self.read(A + 4) == 1

        # 9. Teardown & 0-leak verification
        self.chk('stop', obj, ok=False)  # busy while devices/allocations active
        self.chk('destroyCtx', ctx0)
        self.chk('destroyCtx', ctx1)
        self.chk('destroyDev', dev)
        self.put(R, 'QQ', primary_alloc, norm_alloc)
        self.put(A, 'I4xQQI', 2, R, res_handle, 1)
        self.chk('destroyAlloc', obj, A)
        self.chk('stop',obj,ok=False)
        self.chk('destroyProcess',obj,proc)
        self.chk('destroyProcess',obj,proc,ok=False)
        self.chk('stop', obj)
        self.chk('remove', obj)
        assert not self.pool_live and not self.mapped
        print(f'PASS {self.checks} full WDDM 2.0 ARM64 checks: 2 segments, 2 engines, alloc/paging/submit/preempt/TDR/flip, 0 leaks (checksum={self.checksum:#x})')

if __name__ == '__main__':
    WddmFull().run()
