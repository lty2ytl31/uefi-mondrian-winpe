#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""ARM64 host code under Unicorn. The peripheral, SCM, OS and power DB are test doubles."""
from pathlib import Path
from struct import pack, unpack
import sys
import zlib
from unicorn import UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ
from arm64 import Arm64, base, X0
from boot import db
import r2d

if not __debug__:
    sys.exit("assertions must be enabled")
work = Path(sys.argv[1])
CORE, CC, MMU, PDC = 0x3d00000, 0x3d90000, 0x3da0000, 0xb290000
DATA, HIGH, STATE, DB, ZAP = 0x10000000, 0x800000000, base+0xc0000, base+0xd0000, base+0xf0000
SEQ = 0x1a2b3c4d
CRS, OEM, POOL = base+0x400, base+0xf2000, 0x4000000
TABLE_ERRORS = ['no-table','duplicate','bad-acpi','bad-crc','bad-oem','short-table',
                'bad-format','wrong-chip','hidden','db','pool']
FILES = ('a730_sqe.fw','gmu_gen70000.bin','a730_zap.mdt','a730_zap.b00','a730_zap.b01','a730_zap.b02')
BLOBS = [(work/'firmware'/f).read_bytes() for f in FILES]
CASES = ['ok','current-acpi','denied','no-pas','map','slots','auth','transport','pas32','high32']
FIELDS = ('phase fault retain writes reg value clock accepted wptr rptr scratch fence missing '
          'mmu active ready poisoned zap maps unmaps published calls released').split()


def packet(op, size):
    return (7 << 28 | op << 16 | size | ((1 + op.bit_count()) % 2) << 23 |
            ((1 + size.bit_count()) % 2) << 15)


class Model(Arm64):
    limit = 150000000

    def __init__(self, case):
        super().__init__(work/'checks/first.dll')
        self.peripherals(case)
        for i, blob in enumerate(BLOBS):
            addr = base+0x1000+i*0x20000
            self.u.mem_write(base+16*i, pack('<QQ', addr, len(blob)))
            self.u.mem_write(addr, blob)
        if case == 'hash':
            # The real leading SQE word is already zero.
            self.set(base+0x1000, self.word(base+0x1000) ^ 1)
        self.pool = False
        self.u.mem_map(POOL,0x21000)
        source = 'WinPeGpu' if case == 'current-acpi' else 'GpuResources'
        self.u.mem_write(CRS,(work/'checks/acpi'/(source+'.map')).read_bytes())
        snapshot = bytearray(db())
        snapshot[-16:] = b'never-export-me!'
        self.u.mem_write(DB,bytes(snapshot))
        assert self.call('export_power',DB,OEM) == 1
        table = self.u.mem_read(OEM,2048)
        assert table[:4] == b'OEM7' and table[16:24] == b'K60A730 '
        assert not sum(table)%256 and self.word(OEM+40) == zlib.crc32(table[48:])
        assert b'never-export-me!' not in table
        for key in (b'gfx.lvl',b'mx.lvl',b'cx.lvl',b'SH0',b'MC0',b'ACV',b'CN0'):
            assert table.count(key) == 1
        if case == 'ok':
            (work/'checks/synthetic-oem7.bin').write_bytes(table)
        if case == 'db':
            self.set(DB+4,0)
            assert not self.call('export_power',DB,OEM)
        offset = {'bad-acpi':9,'bad-crc':40,'bad-oem':16,'wrong-chip':36,'bad-format':44,
                  'db':52,'hidden':2047}.get(case)
        if offset is not None:
            table[offset] ^= 1
            if case in ('db','hidden'):
                table[40:44] = pack('<I',zlib.crc32(table[48:]))
            if case != 'bad-acpi':
                table[9] = (table[9]-sum(table)) & 255
        self.table = bytes(table[:-1] if case == 'short-table' else table)

    def peripherals(self, case):
        self.case = case
        self.time = 0
        self.alloc, self.freed, self.hfi, self.doorbells, self.smmu = [], [], [], [], []
        self.hold = False
        self.next = DATA
        self.u.mem_map(CORE, 0xe0000)
        self.u.mem_map(PDC, 0x10000)
        self.u.mem_map(DATA, 0x1400000)
        self.set(CC+0x953c, 0 if case == 'clock' else (1 << 31))
        self.set(CORE+4*0x1f800, int(case != 'running'))
        self.set(CORE+4*0x1f8d0, 0 if case == 'gx-running' else 3)
        self.set(MMU+0x20, (1<<30) | (1<<27) | (11<<9) | 24)
        self.set(MMU+0x24, 0x40000015)
        self.set(MMU+0x28, 0x1220)
        self.set(MMU, 0x402)
        for i in range(6):
            self.set(MMU+0xc00+i*4, 0x20000)
        if case == 'prior-wdog':
            self.set(CORE+4*0x23b05,1)
        if case == 'bank':
            self.set(MMU+0x20000, 1)
        if case == 'asid':
            self.set(MMU+0x22000, 1)
            self.set(MMU+0x22024, 1<<16)
        if case == 'foreign':
            self.set(MMU+0x820, 0x80000401)
        if case == 'route':
            self.set(MMU+0xc14, 0x10000)
        if case == 'fault':
            self.set(MMU+0x20058, 2)
        self.u.hook_add(UC_HOOK_MEM_WRITE, self.on_write, begin=CORE, end=CORE+0xdffff)
        for addr in (CC+0x9318, CC+0x93ec, CC+0x9010, MMU+0x20058, MMU+0x21058):
            self.u.hook_add(UC_HOOK_MEM_READ, self.on_read, begin=addr, end=addr)

    def set(self, addr, val):
        self.u.mem_write(addr, pack('<I', val))

    def word(self, addr):
        return unpack('<I', self.u.mem_read(addr, 4))[0]

    def wide(self, addr):
        return unpack('<Q', self.u.mem_read(addr, 8))[0]

    def reg(self, i):
        return self.word(CORE+4*i)

    def external(self, u, addr, size, _):
        name = self.calls[addr]
        a,b,c,d,e = [u.reg_read(X0+i) for i in range(5)]
        ret = 0
        if name == 'ExAllocatePool2':
            assert not self.pool and a == 64 and b == 0x20800 and c == 0x30333741
            if self.case != 'pool':
                self.pool = True
                ret = POOL
        elif name == 'ExFreePoolWithTag':
            assert self.pool and a == POOL and b == 0x30333741
            self.pool = False
            u.mem_write(POOL,b'\xcc'*0x20800)
        elif name == 'ExEnumerateSystemFirmwareTables':
            assert self.pool and a == 0x41435049 and c == 2048
            count = {'no-table':0,'duplicate':2}.get(self.case,1)
            ids = b'FACPDSDT' + b'OEM7'*count
            u.mem_write(b,ids)
            self.set(d,len(ids))
        elif name == 'ExGetSystemFirmwareTable':
            assert self.pool and a == 0x41435049 and b == 0x374d454f and d == 2048
            assert self.case not in ('duplicate','no-table')
            u.mem_write(c,self.table)
            self.set(e,len(self.table))
        elif name == 'KeQueryInterruptTimePrecise':
            self.time += 1
            ret = self.time*10
            u.mem_write(a, pack('<Q', ret))
        elif name == 'KeDelayExecutionThread':
            assert not a and not b
            self.time += -unpack('<q', u.mem_read(c, 8))[0]//10
            if self.case in ('no-fence','no-rptr','no-reply'):
                self.time += 50000
        elif name == 'KeStallExecutionProcessor':
            self.time += a
            if self.case in ('no-hold','gx-off') and self.hold:
                self.time += 10000
        elif name == 'MmAllocateContiguousMemorySpecifyCache':
            assert 0 < a <= 0x1000000 and not a%4096 and not b and not d and not e
            low = self.case in ('pas32','high32') and len(self.alloc) == 11
            assert c == (0xffffffff if low else (1<<36)-1)
            if self.case != 'oom' or len(self.alloc) != 5:
                ret = self.next
                self.next += a
                assert self.next <= DATA+0x1400000
                self.alloc.append((ret,a))
                u.mem_write(ret, b'\xa5'*min(a,4096))
        elif name == 'MmGetPhysicalAddress':
            assert a == self.alloc[-1][0]
            ret = a+HIGH
            if self.case == 'alias' and len(self.alloc) == 7:
                ret = self.alloc[5][0]+HIGH
            if self.case == 'pas32' and len(self.alloc) == 12:
                ret = 0xc8000000
            if self.case == 'zap-overlap' and len(self.alloc) == 5:
                ret = 0x8b919000
            if self.case == 'db-overlap' and len(self.alloc) == 10:
                ret = 0x80860000
            if self.case == 'meta-overlap' and len(self.alloc) == 12:
                ret = self.alloc[0][0]+HIGH
        elif name == 'MmFreeContiguousMemorySpecifyCache':
            assert (a,b) in self.alloc and (a,b) not in self.freed and not c
            assert not any(u.mem_read(a,min(b,4096)))
            self.freed.append((a,b))
        else:
            return super().external(u, addr, size, _)
        u.reg_write(X0,ret)

    def on_read(self, u, access, addr, size, val, _):
        v = self.word(addr)
        if addr < MMU:
            self.set(addr, v & ~1)   # clock update self-clears
        elif v == 0xffffffff:
            self.set(addr, 0)        # W1C fault status

    def translate(self, bank, va, *, write=False, execute=False):
        """Walk the installed TTBR0, not the CPU allocation array."""
        ttbr = self.wide(MMU+0x20020+4096*bank)
        assert ttbr >> 48 == 2-bank
        mask = 0xfffffffff000
        lo = self.alloc[10-bank][0]
        entry = ttbr
        for shift in (30,21,12):
            ptr = (entry & mask)-HIGH
            assert lo <= ptr < lo+65536
            entry = self.wide(ptr + 8*((va >> shift) & 511))
            if not entry:
                return None
            assert entry & 3 == 3
        assert entry & (1 << 10)
        assert bool(entry & 128) == (not bank and 0x100000 <= va < 0x113000)
        assert not write or not entry & 128
        assert not execute or not entry & (3<<53)
        assert bool(entry & (3<<53)) == (va >= (0x60000000 if bank else 0x200000))
        return (entry & mask) - HIGH + (va & 4095)

    def check_tables(self):
        for i, sid in enumerate((5,0x405,0,0x400,1,0x401)):
            assert self.word(MMU+0x800+4*i) == 0x80000000 | sid
            assert self.word(MMU+0xc00+4*i) & 0x300ff == int(i < 2)
        for i, va in enumerate((0x4000,0x60000000,0x60002000,0x60006000,
                                0x100000,0x200000,0x300000,0x301000,0x302000)):
            ptr, n = self.alloc[i]
            for offset in (0, n-1):
                assert self.translate(int(i < 4), va+offset, execute=i in (0,4)) == ptr+offset
        for bank, gap in [(1,0),(1,0x1000000),(1,0x6000a000),(0,0x4000),(0,0x113000),
                          (0,0x208000),(0,0x303000),(0,0x60002000),(0,0x8b91a000)]:
            assert self.translate(bank,gap) is None
        assert self.translate(0,0x200000) != self.translate(1,0x200000)

    def command(self):
        q = self.translate(1,self.reg(0x1f985),write=True)
        assert self.reg(0x1f985) == 0x60002000 and q == self.alloc[2][0]
        rd, wr = unpack('<II',self.u.mem_read(q+64,8))
        i = len(self.hfi)
        cmd, n = [(4,59),(3,160),(14,2),(30,4),(10,1)][i]
        h = self.word(q+4*(212+rd))
        assert h == ((i+1)<<20 | n<<8 | cmd) and wr == (rd+n+3)&~3
        assert self.hold == (cmd == 10)
        self.hfi.append(cmd)
        if cmd == 10 and self.case != 'gx-off':
            self.set(CORE+4*0x1f8d0,0)
        if self.case == 'no-reply':
            return
        self.set(q+64,wr)
        pos = self.word(q+116)
        assert pos == i*4
        self.u.mem_write(q+4*(1236+pos), pack('<4I',0x10300,h ^ int(self.case == 'bad-ack'),
                                              int(self.case == 'reject'),0xfafafafa))
        self.set(q+116,pos+4)
        self.set(CORE+4*0x1f992,1)
        if self.case == 'cm3-irq':
            self.set(CORE+4*0x1f992,0x8001)
        if self.case=='v7-gfsr': self.set(MMU+0x48,1)
        if self.case=='v7-cb': self.set(MMU+0x20058,2)
        if self.case=='v7-drift': self.set(MMU,0x002b0402)
        if self.case == 'smmu-fault':
            self.set(MMU+0x21058,2)
        if self.case == 'detach':
            self.set(MMU+0xc00,0x20000)

    def submit(self, wptr):
        assert self.hfi == [4,3,14,30,10]
        assert wptr == r2d.BELLS[len(self.doorbells)]
        assert self.reg(0x800) == 0x200000 and self.reg(0x830) == 0x100000
        ring = self.translate(0,self.reg(0x800))
        lo = self.reg(0x806)
        data = unpack('<%dI' % (wptr-lo),self.u.mem_read(ring+4*lo,4*(wptr-lo)))
        self.doorbells.append(wptr)
        if wptr == 10:
            sqe = self.translate(0,self.reg(0x830),execute=True)
            assert self.u.mem_read(sqe,74672) == BLOBS[0][4:]
            assert data == (packet(0x17,1),1<<27,packet(0x48,7),0x94b,3,0x20000000,
                            2,0x301000,0,1<<31)
            assert self.word(self.translate(0,data[7])+12) == 0x11100
            if self.case == 'gx-drop':
                self.set(CORE+4*0x1f8d0,2)
            if self.case == 'link-drop':
                self.set(CORE+4*0x1f980,0)
            if self.case == 'no-rptr':
                return
            if self.case == 'cp-fault':
                self.set(CORE+4*0x821,1)
            if self.case == 'tamper':
                self.set(self.alloc[10][0]+8,3)
        elif wptr == 12:
            assert self.word(STATE+20) == 3
            assert self.u.mem_read(ZAP,2236) == BLOBS[4]
            assert data == (packet(0x66,1),0)
        elif wptr==r2d.END:
            r2d.blit(self,data,SEQ)
            if self.case=='image-rptr':
                self.set(CORE+4*0x806,wptr+1)
                return
        else:
            assert data == (packet(0x3d,3),0x302000,0,SEQ^0x07300302,0x48088501,SEQ,
                            packet(0x46,4),0x88000031,0x300004,0,SEQ)
            if self.case != 'no-write':
                self.set(self.translate(0,data[1],write=True),data[3])
            if self.case != 'no-fence':
                self.set(self.translate(0,data[8],write=True),data[10]+int(self.case == 'stale'))
            if self.case == 'fence-irq':
                self.set(CORE+4*0x23b05,8)
            if self.case == 'late-tamper':
                self.set(self.alloc[10][0]+8,3)
            if self.case=='early-image':
                self.set(self.translate(0,0x300040,write=True),SEQ+1)
        self.set(CORE+4*0x806,wptr)

    def on_write(self, u, access, addr, size, val, _):
        if addr >= MMU:
            assert addr >= MMU+0x800 and size in (4,8)
            self.smmu.append(addr)
            return
        assert size == 4
        i = (addr-CORE)//4
        if getattr(self,"ib",None) and self.ib.active:
            if i==0x1f994:
                assert val in (1<<30,1<<31)
                self.hold=val==1<<30
                if self.hold:self.set(CORE+4*0x1f992,1<<31)
                return
            if i==0x807:
                self.ib.execute(val)
                return
        if i == 0x1f800 and not val:
            assert self.reg(0x1f993)==0xffffffff
            assert self.reg(0x23b06)==(0xff00003f if self.case=='ao-real' else 0xffffffff)
            self.check_tables()
            cache = self.translate(1,0x4000,execute=True)
            assert self.u.mem_read(cache,56492) == BLOBS[1][16*13+476:16*13+476+56492]
            self.set(CORE+4*0x1f81c,0x200 if self.case == 'cm3' else 0x100)
            if self.case == 'ahb-irq':
                self.set(CORE+4*0x23b05,32)
        elif i == 0x1f986:
            self.set(CORE+4*0x1f980,1)
        elif i == 0x1f991:
            self.set(CORE+4*0x1f992,self.reg(0x1f992)&~val)
        elif i == 0x1f994:
            if val == 1:
                self.command()
            else:
                if val == 1<<31:
                    assert self.hold and self.doorbells == r2d.BELLS
                    self.hold = False
                    if self.case == 'late-wdog':
                        self.set(CORE+4*0x23b05,1)
                    return
                assert val == 1<<30 and len(self.hfi) == 4
                self.hold = True
                if self.case != 'no-hold':
                    self.set(CORE+4*0x1f992,1<<31)
        elif i == 0x807:
            self.submit(val)

    def report(self):
        self.call('report',STATE,base+256)
        return dict(zip(FIELDS,unpack('<%dI'%len(FIELDS),self.u.mem_read(base+256,len(FIELDS)*4))))

    def run(self):
        case = self.case
        status = self.call('start',STATE,CASES.index(case) if case in CASES else 0,
                           base,CRS,ZAP,SEQ) & 0xffffffff
        assert not self.pool
        s = self.report()
        print(f"{case:14} status={status:08x} phase={s['phase']:2} fault={s['fault']:2} "
              f"mmu={s['mmu']} HFI={self.hfi} WPTR={self.doorbells} PAS={s['calls']}",flush=True)
        assert self.call('repeat',STATE,base) & 0x80000000
        assert s == self.report()
        if case in ('ok','pas32'):
            assert not status and s['phase'] == 16 and not s['fault'], s
            assert not self.hold
            assert s['accepted'] == 5 and s['ready'] and not s['poisoned']
            assert s['wptr'] == s['rptr'] == r2d.END and s['scratch'] == SEQ^0x07300302
            assert s['fence'] == SEQ and s['active'] and s['retain']
        else:
            assert status & 0x80000000 and s['phase'] != 16, s
            if case in ('current-acpi','denied','no-pas','hash') or case in TABLE_ERRORS:
                assert not s['maps'] and not self.alloc
                assert s['missing'] == (0x5f8 if case == 'current-acpi' else 0)
            if case in ('map','oom','db','slots','alias','high32','zap-overlap',
                        'db-overlap','meta-overlap'):
                assert s['released'] and not s['retain'] and not s['writes']
                assert not self.smmu
            if case in ('bank','asid','foreign','route','fault'):
                assert not self.smmu and s['fault'] == 6, s
            failures = {'gx-running':5,'gx-off':10,'clock':4,'running':5,'cm3':8,'no-reply':10,'bad-ack':12,
                        'reject':12,'smmu-fault':8,'detach':8,'no-hold':10,'cp-fault':8,
                        'no-rptr':10,'auth':13,'transport':13,'tamper':13}
            if case in failures:
                assert s['fault'] == failures[case], s
            if case in ('no-rptr','cp-fault','tamper','auth','transport'):
                assert self.doorbells == [10]
                assert s['calls'] == {'auth':3,'transport':1}.get(case,0)
                assert bool(s['poisoned']) == (case in ('auth','transport'))
            elif case in ('no-write','stale','no-fence','late-tamper'):
                assert self.doorbells == [10,12,23]
                assert s['fault'] == {'no-write':15,'stale':14,'no-fence':10,'late-tamper':8}[case]
            else:
                assert not self.doorbells and not s['calls']
        if s['retain']:
            assert self.call('release',STATE,0) & 0xffffffff == 0x80000011
            assert not self.freed and not self.report()['unmaps']
        if not s['released']:
            assert not self.call('release',STATE,1)
        assert self.call('release',STATE,1) & 0x80000000
        assert self.report()['unmaps'] == s['maps'] and sorted(self.freed) == self.alloc


cases = CASES + TABLE_ERRORS + ['hash','oom','clock','gx-running','gx-off','running','bank','asid','foreign','route','fault',
                 'alias','cm3','no-reply','bad-ack','reject','smmu-fault','detach','no-hold',
                 'cp-fault','no-rptr','tamper','no-write','stale','no-fence','late-tamper',
                 'zap-overlap','db-overlap','meta-overlap']
if __name__ == '__main__':
    for case in cases:
        Model(case).run()
    print(f'{len(cases)} offline scenarios passed. No real GPU, PAS authentication or graphics API.')
