#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise K60 DDR16 SEC and BDS functions built with DEBUG_CLANGPDB.

Run from the firmware checkout with the matching build tree and boot image.
Needs python3-pefile, python3-unicorn and device-tree-compiler, plus acpiexec.
This is a component test with mocked HOB and protocol calls, not a full boot.
"""
import argparse
import re
import runpy
import struct
import subprocess
from pathlib import Path
import pefile
import unicorn as u
from unicorn.arm64_const import (
    UC_ARM64_REG_SP,
    UC_ARM64_REG_X0,
    UC_ARM64_REG_X29,
    UC_ARM64_REG_X30,
    UC_ARM64_REG_PC,
)

root = Path("Build/mondrianWinPeDdr16Pkg/DEBUG_CLANGPDB")
aarch = root / "AARCH64"
sec = aarch / "SiliciumPkg/Sec/Sec/DEBUG/Sec.dll"
bds = aarch / "MdeModulePkg/Universal/BdsDxe/BdsDxe/DEBUG/BdsDxe.dll"
FDT, BASE, BUF, END = 0xB6760000, 0x100000, 0x300000, 0x3FF000
fmt = struct.Struct("<32sQQIIIII4x")
banks = [
    (0x80000000, 0x6A000000),
    (0xF4600000, 0xBA00000),
    (0x800000000, 0x35300000),
    (0x835900000, 0x1E00000),
    (0x840000000, 0x140000000),
    (0x980000000, 0x200000000),
]
merged = banks[:4] + [(0x840000000, 0x340000000)]


def tree(banks, reserved="", header="", size=16, extra=""):
    regs = " ".join("%d 0x%x %d 0x%x" % (a >> 32, a & 0xFFFFFFFF, b >> 32, b & 0xFFFFFFFF) for a, b in banks)
    dts = """/dts-v1/;
    %s
    / {
        #address-cells = <2>; #size-cells = <2>; compatible = "xiaomi,mondrian";
        memory@900000000 {
            device_type = "memory";
            %s
            reg = <%s>;
        };
        %s
        %s
    };""" % (
        header,
        "ddr_size = <%d>;" % size if size else "",
        regs,
        reserved,
        extra,
    )
    return subprocess.check_output(["dtc", "-q", "-I", "dts", "-O", "dtb"], input=dts.encode())


# Keep candidate DDR completely unmapped: a stray read or write faults.
class Arm:
    def __init__(self, path):
        self.uc = u.Uc(u.UC_ARCH_ARM64, u.UC_MODE_ARM)
        self.uc.mem_map(BASE, 0x300000)
        self.uc.mem_map(FDT, 0x100000)
        self.uc.mem_write(BASE, pefile.PE(str(path)).get_memory_mapped_image())
        sym = path.with_suffix(".map")
        self.addr = {
            k: BASE + int(off, 16)
            for off, k in re.findall(r"^([0-9a-fA-F]+)\s+\w+\s+\d+\s+(\w+)$", sym.read_text(), re.M)
        }
        self.uc.reg_write(UC_ARM64_REG_SP, BUF + 0x40000)
        self.uc.reg_write(UC_ARM64_REG_X29, BUF + 0x40930)
        self.uc.reg_write(UC_ARM64_REG_X30, END)

    def arg(self, i):
        return self.uc.reg_read(UC_ARM64_REG_X0 + i)

    def run(self, start, stop=END, *args):
        for i, v in enumerate(args):
            self.uc.reg_write(UC_ARM64_REG_X0 + i, v)
        try:
            # Vendor trees contain dozens of reservation siblings and phandles.
            self.uc.emu_start(start, stop, count=10_000_000)
        finally:
            pc = self.uc.reg_read(UC_ARM64_REG_PC)
            if pc != stop:
                print("unexpected PC", hex(pc - BASE))
        assert pc == stop

    def read(self, p, n):
        return bytes(self.uc.mem_read(p, n))

    def write(self, p, data):
        self.uc.mem_write(p, data)

    def ptr(self, p, val):
        self.write(p, struct.pack("<Q", val))


def init(blob, addr=FDT):
    arm = Arm(sec)
    arm.ptr(arm.addr["gSecEntryArg0"], addr)
    arm.write(FDT, blob)
    arm.run(arm.addr["GetMemoryMap"], END, BUF, BUF + 8)
    base, count = struct.unpack("<QB", arm.read(BUF, 9))
    assert 0 < count < 128
    raw = arm.read(base, count * fmt.size)
    # MemoryPeim performs the same sort before the SEC constructor runs.
    rows = sorted(fmt.iter_unpack(raw), key=lambda r: r[1])
    for a, b in zip(rows, rows[1:]):
        if a[1] >= 0x80000000:
            assert a[1] + a[2] <= b[1], (a, b)
    arm.write(base, b"".join(fmt.pack(*row) for row in rows))
    arm.run(arm.addr["PublishDdrMap"], arm.addr["BuildGuidDataHob"])
    assert arm.arg(0) == arm.addr["gMondrianDdrMapHobGuid"]
    result = arm.read(arm.arg(1), arm.arg(2))
    n = struct.unpack_from("<I", result, 88)[0]
    spans = [struct.unpack_from("<QQ", result, 96 + i * 16) for i in range(n)]

    return result, spans, rows


def probe_model(arm, mode):
    cc, base = 0xaf08000, 0xae00000
    regs = [0,4,16,0x94000,0x94004,0x94008,0x9403c,0x94110,0x9411c,0x942a8,
            0x36284,0x36288,0x3628c,0x36294,0x36298,0x362a4,0x362ac,0x362b0,0x36800,0x36804]
    clocks = [0x1000,0xa4,12,36,40,4]
    regs += [0x362b4,0x360ac]
    if not str(mode).startswith('trace'): assert 'K60 READ ONLY'.encode('utf-16le') in arm.read(BASE,BUF-BASE)
    stamp = [0]
    def timer(mu,pc,size,user):
        op = int.from_bytes(arm.read(pc,4),'little')
        if op & 32:
            value=stamp[0]
            if mode!='counter':stamp[0]+=960
        else:value=19200000
        mu.reg_write(UC_ARM64_REG_X0+(op&31),value)
        mu.reg_write(UC_ARM64_REG_PC,pc+4)
    code=arm.read(BASE,BUF-BASE)
    for m in re.finditer(rb'[\x00-\x3f]\xe0\x3b\xd5',code):
        pc=BASE+m.start()
        if pc%4==0:arm.uc.hook_add(u.UC_HOOK_CODE,timer,begin=pc,end=pc)
    observed=[]
    def access(mu,kind,addr,size,value,ctx):
        assert kind==u.UC_MEM_READ and size==4, (kind,hex(addr))
        observed.append(addr)
        if addr>=cc:
            assert addr-cc in clocks
            val=0x80000000 if addr==cc+4096 else 1
            if mode=='off':val=0
        else:
            n=regs.index(addr-base)
            val=0x10001+n*2
            hz=mode if isinstance(mode,int) else 60
            if str(mode).startswith("trace"):
                if n==0:val=0x80050000
                if n==20:val=0x80000001
            if n==14:val=((65533+stamp[0]*hz//19200000)&65535)<<16
            if n==17:val=stamp[0]//100%3200
            if mode in ('frozen','trace-still') and n==14:val=1
            if mode=='trace-slow' and n==14:val=(stamp[0]//6552000)<<16
            if mode=='still' and n==17:val=5
            if mode=='zero':val=0
            if mode=='ones':val=0xffffffff
        arm.write(addr,struct.pack('<I',val))
    for start,length in [(base,0x95000),(cc,8192)]:
        arm.uc.mem_map(start,length)
        arm.uc.hook_add(u.UC_HOOK_MEM_READ|u.UC_HOOK_MEM_WRITE,access,begin=start,end=start+length-1)
    return observed,stamp

def acpi(hob, gpu=None, case="valid", lease=None, panel=None, probe=None, trace='trace'):
    arm = Arm(bds)
    if probe: reads,stamp=probe_model(arm,probe[0])
    elif hob[-8:-4]==bytes.fromhex("0a024200"):probe_model(arm,trace)
    frames=[]
    bs, acpi, bios, orig = BUF + 0x10000, BUF + 0x11000, BUF + 0x12000, BUF + 0x13000
    arm.write(
        BUF,
        struct.pack("<HHI", 4, len(hob) + 24, 0) + arm.read(arm.addr["gMondrianDdrMapHobGuid"], 16) + hob,
    )
    arm.ptr(arm.addr["gBS"], bs)

    arm.ptr(bs+0xf8,END+48)
    arm.ptr(bs + 0x140, END + 4)
    arm.ptr(acpi, END + 8)
    arm.ptr(bios, END + 12)
    arm.ptr(bios + 16, END + 16)
    arm.ptr(bios + 24, END + 20)
    arm.write(orig, struct.pack("<BBHIIHBQQ", 19, 31, 0x1100, 0, 0, 0x101, 1, 0, 0))
    tables = []
    maps = []
    removed = []
    hooks = []
    resources, pool, cmd = BUF+0x15000, BUF+0x80000, 0x80860000
    allocated = []
    if gpu:
        rows, source, reference = gpu
        descriptor = struct.Struct("<HHI16xIIQQ")
        entries = []
        for _, start, size, action, kind, caps, *_ in rows:
            if action != 1 or kind != 5:
                continue
            if case == "missing" and start == cmd:
                continue
            if case == "short" and start == 0x8b91a000:
                size -= 4096
            entries.append(descriptor.pack(3,descriptor.size,0,kind,caps,start,size))
            if case == "duplicate" and start == cmd:
                entries.append(entries[-1])
        arm.write(resources,b"".join(entries)+struct.pack("<HHI",0xffff,8,0))
        hooks = [arm.addr["GetHobList"], END+24, END+28]
        arm.ptr(bs+0x40,END+24)
        arm.ptr(bs+0x48,END+28)
        # For missing reservations and DDR fallback any read must fault.
        if (case not in ("missing","short","duplicate") or (case=="short" and reference is None)) and hob[0] == 1:
            arm.uc.mem_map(cmd,0x20000)
            arm.write(cmd,source if case != "malformed" else bytes(0x20000))
        if case == "changing":
            def change(mu, pc, size, user):
                if arm.arg(1) == cmd:
                    arm.write(cmd+0x1ffff,b"\x42")
            p = arm.addr["CompareMem"]
            arm.uc.hook_add(u.UC_HOOK_CODE,change,begin=p,end=p)

    # Mock only the firmware interfaces. The table formats, addresses
    # and checksums are produced by the actual code in BdsDxe.
    token = BUF+0x20000
    native = "gMondrianGpuLeaseHobGuid" in arm.addr
    ops, probes, captures, halts = [], [], [], []
    if native:
        hooks.extend([END+36,END+40,END+44])
        arm.ptr(bs+0xb0,END+40)
        arm.ptr(bs+0x98,END+44)
        hooks.extend([arm.addr["GetNextGuidHob"], END+32])
        arm.ptr(acpi+8,END+32)
        if lease:
            grant, fail, result = lease
            guid = arm.read(arm.addr["gMondrianGpuLeaseHobGuid"],16)
            arm.write(token,struct.pack("<HHI",4,24+len(grant),0)+guid+grant)

            owner = BUF+0x25000
            arm.ptr(owner,1 if fail=="old-owner" else 2)
            arm.ptr(owner+8,END+36)
            tbus=(0x3de9000,0x3ded000)
            def device():
                for base in (*tbus,0x3d0f000,0x3d7e000,0x3d99000,0x17a20000,0x17a21000):
                    arm.uc.mem_map(base,4096)
                for a in (0x3d7e000,0x3d99058,0x3d99358,0x3d9958c):
                    arm.write(a,struct.pack("<I",1))
                arm.ptr(0x3d0f118,2 if fail=="early-ack" else 0)
                def request(mu,kind,addr,size,val,ctx):
                    assert ops==[1] and probes==expected
                    assert size==4 and val==len(halts)+1 and val<=2
                    halts.append(val)
                    ack=val
                    if fail=="client" and val==1: ack=0
                    if fail=="gbif" and val==2: ack=1
                    if fail=="floating": ack=0xffffffff
                    if fail=="overlap" and val==2: ack=3
                    arm.ptr(0x3d0f118,ack)
                arm.uc.hook_add(u.UC_HOOK_MEM_WRITE,request,begin=0x3d0f114,end=0x3d0f114)
                arm.ptr(0x17a20000,0x20700)
                arm.write(0x17a2000c,struct.pack("<I",0x80008000))
                arm.ptr(0x17a214f8,int(fail!="busy"))
                for i,base in enumerate(tbus):
                    arm.ptr(base,65536 if fail=="prehalt" else 0)
                    arm.ptr(base+0x138,int(fail==f"pending{i}"))
                    arm.ptr(base+0x178,int(fail=="stale"))
                def capture(mu,kind,addr,size,val,ctx):
                    assert ops==[1,4] and halts==[1,2]
                    base=addr-0x130
                    assert base in tbus and size==8 and val in (128,262144,0)
                    if val==262144:
                        captures.append(base)
                    arm.ptr(base+0x178,int(val==262144 and fail!="timeout"))
                    if fail=="lost" and val==0:
                        arm.ptr(0x3d7e000,0)
                arm.uc.hook_add(u.UC_HOOK_MEM_WRITE,capture,begin=tbus[0],end=tbus[1]+4095)

            def monitor(mu,pc,size,ctx):
                assert ops==[1]
                fn,info,arg=map(arm.arg,range(3))
                assert info==1
                if fn==1:
                    assert arm.arg(6)==12345 and arg==13
                else:
                    assert not arm.arg(6)
                    probes.append((fn,arg))
                    assert probes==expected[:len(probes)]
                interrupted=fn==0x42000207 and fail in ("resume","stuck")
                mu.reg_write(UC_ARM64_REG_X0,int(interrupted or fail=="stuck" and fn==1))
                mu.reg_write(UC_ARM64_REG_X0+6,12345)
                mu.reg_write(UC_ARM64_REG_X0+1,int(fail!="unsupported" or arg!=13))
                mu.reg_write(UC_ARM64_REG_PC,pc+4)
            expected=[(0x42000601,0x02000200+i) for i in (1,2,5,6,7)]+[(0x42000207,13)]
            for ins in re.finditer(struct.pack("<I",0xd4000003),arm.read(BASE,BUF-BASE)):
                pos=BASE+ins.start()
                arm.uc.hook_add(u.UC_HOOK_CODE,monitor,begin=pos,end=pos)

    panelbuf=BUF+0x29000
    if panel:
        proof,error,issued=panel
        guid=arm.read(arm.addr["gMondrianPanelLeaseHobGuid"],16)
        arm.write(panelbuf,struct.pack("<HHI",4,len(proof)+24,0)+guid+proof)
    def fake(mu, pc, size, user):
        ret = 0
        if pc == arm.addr["GetFirstGuidHob"]:
            if arm.arg(0)==arm.addr.get("gMondrianPanelLeaseHobGuid"):
                ret=panelbuf if panel else 0
            elif native and arm.arg(0) == arm.addr["gMondrianGpuLeaseHobGuid"]:
                ret = token if lease else 0
            else:
                assert arm.arg(0) == arm.addr["gMondrianDdrMapHobGuid"]
                ret = BUF
        elif panel and pc==arm.addr["GetNextGuidHob"] and arm.arg(0)==arm.addr["gMondrianPanelLeaseHobGuid"]:
            assert arm.arg(1)==panelbuf+24+len(proof)
            ret=panelbuf if error=="duplicate" else 0
        elif native and pc == arm.addr["GetNextGuidHob"]:
            assert lease and arm.arg(1)==token+24+len(grant)
            ret = token if fail=="duplicate" else 0
        elif pc==END+36:
            op=arm.arg(0)
            assert arm.arg(1)==13 and arm.read(arm.arg(2),48)==grant
            ops.append(op)
            if op==4:
                assert ops==[1,4] and halts==[1,2] and not captures
                for i,base in enumerate(tbus):
                    arm.ptr(base,65536)
                    arm.ptr(base+32,0 if fail=="halt" and i else 2)
                if fail=="lost-arb": arm.ptr(0x3d0f118,0)
            if op==2:
                assert probes==expected and captures==list(tbus)
                for addr in (0x3d99058,0x3d99358,0x3d9958c,0x3d0f118,*tbus):
                    arm.write(addr,bytes(4))
                arm.write(0x3d0f114,struct.pack("<I",2 if fail=="release" else 0))
                arm.ptr(tbus[0]+32,0)
                arm.ptr(tbus[1]+32,2 if fail=="wedged" else 0)
                arm.ptr(0x3d7e340,int(fail!="gx"))
                if fail=="late-busy":
                    arm.ptr(0x17a214f8,0)
            if (op==4 and fail=="freeze") or (op==1 and fail=="denied") or (op==2 and fail=="seal"):
                ret=(1<<63)|15
            else:
                arm.write(arm.arg(3),bytes(4) if fail=="echo" else grant[12:16])
        elif pc == END+32:
            if panel:assert arm.arg(1)==321 and issued.pop()[:4]==b"KPNL"
            else:assert arm.arg(1)==123 and result.pop()[:4]==b"K9GP"
        elif gpu and pc == arm.addr["GetHobList"]:
            ret = resources
        elif pc == END + 24:
            assert arm.arg(0) == 4 and arm.arg(1) == 0x20000 and not allocated
            if case == "oom":
                ret = (1 << 63) | 9
            else:
                allocated.append(pool)
                arm.ptr(arm.arg(2),pool)
        elif pc == END + 28:
            assert allocated.pop() == arm.arg(0)
            assert not any(arm.read(pool,0x20000))
        elif pc==END+40:
            assert lease and arm.arg(0)==2 and arm.arg(1)==arm.addr["gMondrianGpuOwnerProtocolGuid"]
            assert arm.read(arm.arg(3),8)==struct.pack("<Q",8)
            if fail in ("absent","multiple"):
                ret=(1<<63)|(14 if fail=="absent" else 5)
            else:
                arm.ptr(arm.arg(4),1234)
        elif pc==END+44:
            assert arm.arg(0)==1234 and arm.arg(1)==arm.addr["gMondrianGpuOwnerProtocolGuid"]
            arm.ptr(arm.arg(2),owner)
            if fail not in ("denied","echo"):
                device()
        elif pc==END+48: assert arm.arg(0)==100
        elif pc == END + 4:
            guid = arm.arg(0)
            assert guid in [arm.addr[k] for k in ["gEfiAcpiTableProtocolGuid", "gEfiSmbiosProtocolGuid"]]
            arm.ptr(arm.arg(2), acpi if guid == arm.addr["gEfiAcpiTableProtocolGuid"] else bios)
        elif pc == END + 8:
            body = arm.read(arm.arg(1), arm.arg(2))
            if body[:4]==b"KFRM":
                assert len(body)==84 and not sum(body)%256
                ar,_,_,_,_,_,_,count,delta,_,elapsed,samples=struct.unpack_from('<12I',body,36)
                assert ar==0x80000001 and elapsed<=750000 and samples>0
                assert count=={'trace':6,'trace-still':0,'trace-slow':2}[trace]
                if trace=='trace-slow':assert 341100<=delta<=341400
                frames.append(count)
            elif body[:4]==b"KPRB":
                assert len(body)==268 and not sum(body)%256 and body[4:9]==struct.pack('<IB',268,1)
                if probe:probe[1].append((body,reads,stamp[0]))
            elif panel and body[:4] in (b"KPNL",b"SSDT"):
                if error==body[:4]:ret=(1<<63)|9
                else:
                    arm.ptr(arm.arg(3),321)
                    issued.append(body)
            elif lease and body[:4] in (b"K9GP",b"SSDT"):
                if fail == body[:4]:
                    ret = (1<<63)|9
                else:
                    arm.ptr(arm.arg(3),123)
                    result.append(body)
            else:
                tables.append(body)
        elif pc == END + 20:
            arm.ptr(arm.arg(3), orig)
            arm.write(arm.arg(1), struct.pack("<H", 0x1100))
        elif pc == END + 12:
            rec = arm.read(arm.arg(3), 33)
            assert rec[0:2] == bytes([19, 31]) and rec[12:15] == b"\x01\x01\x01" and not any(rec[15:])
            a, b = struct.unpack_from("<II", rec, 4)
            maps.append((a << 10, (b + 1 - a) << 10))
            arm.write(arm.arg(2), struct.pack("<H", 0x1200 + len(maps)))
        elif pc == END + 16:
            removed.append(arm.arg(1))
        else:
            assert pc in [arm.addr["DebugPrint"], arm.addr["DebugPrintLevelEnabled"]]
        mu.reg_write(UC_ARM64_REG_X0, ret)
        mu.reg_write(UC_ARM64_REG_PC, mu.reg_read(UC_ARM64_REG_X30))

    for p in hooks + [END+48] + [arm.addr[k] for k in ["GetFirstGuidHob", "DebugPrint", "DebugPrintLevelEnabled"]] + [
        END + 4 * i for i in range(1, 6)
    ]:
        arm.uc.hook_add(u.UC_HOOK_CODE, fake, begin=p, end=p)
    arm.run(arm.addr["UpdateAcpiTables"])
    if not probe and hob[-8:-4]==bytes.fromhex("0a024200"):
        assert len(frames)==1
    if lease:
        if result:
            assert ops==[1,4,2] and probes==expected and captures==list(tbus)
        elif ops:
            assert ops in ([1,3],[1,4,3],[1,4,2,3]),ops
        if fail in ("old-owner","prehalt","early-ack","busy","denied","unsupported","stuck"):
            assert not halts and not captures
        if fail in ("client","floating"):
            assert ops==[1,3] and halts==[1] and not captures
        if fail in ("gbif","overlap"):
            assert ops==[1,3] and halts==[1,2] and not captures
        if fail in ("freeze","lost-arb","halt"):
            assert ops==[1,4,3] and not captures
        if fail in ("absent","multiple","old-owner"):
            assert not ops
        if fail in ("wedged","gx","late-busy","seal",b"K9GP",b"SSDT"):
            assert ops==[1,4,2,3]
        if fail in ("absent","echo","denied"):
            assert not probes and not captures
    assert not allocated
    if gpu and (case=="valid" or (case=="short" and reference is None)) and hob[0] == 1 and source[40:42] == b'\4\0':
        rail = tables.pop()
        assert len(rail) == 48 and rail[:4] == b"OEM8" and not sum(rail)%256
        assert rail[16:24] == b"K60TS001" and rail[36:] == struct.pack("<I8s",0x40120,b"ldoc2")
    if gpu and case == "valid" and hob[0] == 1:
        if reference is None: assert len(tables)==1
        else: assert len(tables) == 2 and tables[1] == reference
    else:
        assert len(tables) == 1, case
    t = tables[0]
    assert t[:4] == b"SRAT" and sum(t) % 256 == 0 and len(t) == struct.unpack_from("<I", t, 4)[0]
    assert maps == (merged if hob[0] == 1 else []), maps
    assert removed == ([0x1100] if hob[0] == 1 else [])
    return t


def verify_footprint(v, image, gpu_work=None, userdata=False):
    fd, fv = v["payload"](image)
    tables = v["read_tables"](fv, userdata)
    if gpu_work and b'MRES' in tables[b'SSDT']:
        # No display owner exists. Check the candidate separately from _CRS.
        import tempfile
        with tempfile.TemporaryDirectory() as td:
            paths=[]
            for key in (b'DSDT',b'SSDT'):
                path=Path(td)/key.decode()
                path.write_bytes(tables[key])
                paths.append(path)
            cmds=';'.join(fr'evaluate \_SB.PNL0.{n}' for n in ('_HID','PHOF','MRES','_CRS'))
            log=subprocess.check_output(['acpiexec','-b',cmds,*paths],stderr=subprocess.STDOUT,text=True)
        assert '"K60P1440"' in log and 'failed' not in log.lower()
        assert [int(n,16) for n in re.findall(r'\[Integer\] = ([0-9A-F]+)',log)]==[1,0,0,0]
        buffers=[bytes.fromhex(''.join(re.findall(r'\b[0-9A-F]{4}: ([0-9A-F ]+)',s,re.M)))
                 for s in log.split('[Buffer] Length ')[1:]]
        end=bytes([121,0])
        res=b''.join(struct.pack('<BHBII',134,9,1,base,size) for base,size in
                     [(0xae00000,0x84000),(0xae94000,0x400)])
        assert buffers==[res+struct.pack('<BHBBI',137,6,1,1,115)+end,end],buffers
        print('PNL0 dormant MDSS/DSI0 GSI 115 verified, no active lease or IRQ')
    install=root.parent.name=="mondrianWin11InstallPkg"
    if install:
        assert b"SSDT" not in tables and all(x not in fv for x in (b"K60P1440",b"K60G0730"))
    if userdata and (gpu_work or install):
        v["touch_aml"](tables)
        del tables[b"K60TS001"]
    if userdata:
        v["ufs_aml"](tables)
        del tables[b"K60UFS01"]
    assert set(tables) == {b"FACP", b"APIC", b"GTDT", b"DSDT", b"PPTT"} | (set() if install else {b"SSDT"})
    assert fd == (root / "FV/SILICIUM_UEFI.fd").read_bytes()
    for path, data in ((sec, fd), (bds, fv)):
        pe = pefile.PE(str(path))
        section = next(s for s in pe.sections if s.Name.startswith(b".text"))
        # GenFv relocates the SEC absolute entry literal to the FD base.
        mapped = pe.get_memory_mapped_image(ImageBase=0xA7400000 if path == sec else 0)
        pos = section.VirtualAddress
        assert data.count(mapped[pos : pos + section.Misc_VirtualSize]) == 1, path
    # Before the FDT is read, SEC and the DXE modules contain the same fallback.
    print("Static fallback in the packed image:")
    fallback = v["memory_ranges"](fd, fv, 5)
    v["aml"](tables, bool(gpu_work))
    if gpu_work and root.parent.name != "mondrianScmPkg":
        assert tables[b"SSDT"] == (gpu_work/"checks/acpi/GpuResources.aml").read_bytes()
    return tables, fallback


def run_tests():
    global root, aarch, sec, bds
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--save", type=Path)
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--a730-work", type=Path, help="resource profile after tests/first.sh")
    profiles.add_argument("--a730-probe", action="store_true", help="original read-only probe")
    profiles.add_argument("--ufs-flat", action="store_true", help="isolated userdata profile")
    profiles.add_argument("--touch-work", type=Path, help="combined GT9916/UFS/A730 profile")
    profiles.add_argument("--win11-install",action="store_true")
    profiles.add_argument("--k9gp", type=Path, help="0.4.0.9 build directory")
    parser.add_argument("--msi16", action="store_true", help="Require the exact BUS1 16-SPI test frame")
    parser.add_argument("--ecam", action="store_true", help="Check both RC0 ECAM buses")
    parser.add_argument("--wifi", action="store_true", help="Require RC0 installer Device pages")
    args = parser.parse_args()
    if args.wifi and not args.win11_install:
        parser.error("--wifi requires --win11-install")
    if args.win11_install: args.ufs_flat=True
    if args.k9gp:
        args.touch_work = args.k9gp/"bringup"
    if args.touch_work:
        args.a730_work, args.ufs_flat = args.touch_work, True
    if not __debug__:
        raise RuntimeError("Assertions are required")
    v = runpy.run_path(str(Path(__file__).with_name("verify-winpe-hw.py")))
    if args.a730_work or args.a730_probe or args.ufs_flat:
        profile = "Resources" if args.a730_work else "Probe"
        build = Path(f"Build/mondrianA730{profile}Pkg/DEBUG_CLANGPDB")
        if args.ufs_flat:
            build = Path("Build/mondrianUserdataPkg/DEBUG_CLANGPDB")
        if args.touch_work:
            build = Path("Build/mondrianTouchPkg/DEBUG_CLANGPDB")
        if args.k9gp:
            build = Path("Build/mondrianScmPkg/DEBUG_CLANGPDB")
        if args.win11_install: build=Path("Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB")
        aarch, sec, bds = (build / path.relative_to(root) for path in (aarch,sec,bds))
        root = build
    tables, fallback = verify_footprint(v, args.image, args.a730_work, args.ufs_flat)
    if args.a730_work or args.win11_install:
        snapshot = runpy.run_path("drivers/k60-a730/tests/boot.py")["db"]()
        if args.touch_work or args.win11_install:
            snapshot = bytearray(snapshot)
            struct.pack_into('<4H',snapshot,40,4,168,0x600,1)
            struct.pack_into('<8s8xIHH',snapshot,312,b'ldoc2',0x40120,0,0)
            snapshot = bytes(snapshot)
        reference = None if args.win11_install else (args.a730_work/"checks/synthetic-oem7.bin").read_bytes()
        if not args.win11_install: assert len(reference) == 2048 and reference[:4] == b"OEM7" and not sum(reference)%256
    expected = [
        (0x80640000, 0x80800000),
        (0x808F4000, 0x80900000),
        (0x85200000, 0x85700000),
        (0x85E00000, 0x88000000),
        (0x8B91C000, 0x8BA00000),
        (0xA2E00000, 0xA6B80000),
        (0xA6E40000, 0xA6F00000),
        *fallback[:3],
        (0xBAB00000, 0xDF000000),
        (0xF4600000, 0x100000000),
        (0x800000000, 0x835300000),
        (0x835900000, 0x837700000),
        (0x840000000, 0xB80000000),
    ]

    def test(name, dt, code, wanted, addr=FDT, markers=0, rejected=None):
        h, spans, rows = init(dt, addr)
        assert h[0] == code and spans == wanted, (name, h[:8], spans)
        flags, hint = struct.unpack_from("<I44s", h, 96 + 40 * 16)
        assert flags == markers, (name, flags)
        assert hint[-1] == 0
        hint = hint.split(b"\0", 1)[0].decode("ascii")
        assert bool(hint) == (code == 4), (name, hint)
        if rejected is not None:
            assert hint == rejected, (name, hint)
        for start, end in spans:
            assert end <= 0xA7000000 or start >= 0xA7400000
            assert end <= 0xE0B00000 or start >= 0xE55F3000
        assert len(rows) < 128
        if args.k9gp:
            for base in (0x3d0f000,0x3d7e000,0x3d99000,0x3de9000,0x3ded000):
                assert [row[2] for row in rows if row[1]==base]==[4096]
        if args.win11_install:
            # Device attribute enum in MdePkg/Include/Library/ArmLib.h.
            for pa in (0xae00000,0xae36000,0xaf08000,0xaf09000,0x17d91000,0x17d92000,0x17d93000):
                matched=[r for r in rows if r[1]<=pa and r[1]+r[2]>=pa+4096]
                assert len(matched)==1 and matched[0][-1]==6,(hex(pa),matched)
        if args.wifi:
            for pa in (0x162000,0x17b000,0x17c000,0x19c000,0x1c00000,0x1c01000,
                       0x1c02000,0x1c06000,0x1c07000,0x60000000,0x60001000,0x60100000,
                       0x15000000,0x17a20000,0x17a21000,0xf150000,0xf151000,0xf152000,
                       0xf15e000,0xf15f000,0xf160000,0xf1cc000):
                mm=[r for r in rows if r[1]<=pa and r[1]+r[2]>=pa+4096]
                assert len(mm)==1 and mm[0][-1]==6,(hex(pa),mm)
            if args.ecam:
                for page in range(0x60000000,0x60200000,4096):
                    assert [x[-1] for x in rows if x[1]<=page<x[1]+x[2]]==[6]
                io=[x for x in rows if x[1]<0x64000000 and x[1]+x[2]>0x60200000]
                assert [(x[1],x[2],x[-1]) for x in io]==[(0x60201000,4096,6)]
                if name=='six':print('PASS RC0 512 ECAM pages, 1 reserved iATU Device page, BAR unmapped')
            else:
                assert not any(x[1]<0x64000000 and x[1]+x[2]>0x60101000 for x in rows)
                if name=='six':print('PASS RC0 22 unique Device pages, BAR and unused config space unmapped')
        eligible = []
        for label, a, sz, hob, res, caps, kind, attr in rows:
            if hob == 1 and res == 0 and kind in (4, 7):
                assert a % 4096 == sz % 4096 == 0 and sz and caps == 0x703C07 and attr == 1
                if eligible and eligible[-1][1] == a:
                    eligible[-1] = (eligible[-1][0], a + sz)
                else:
                    eligible.append((a, a + sz))
        assert spans == eligible
        gpu = (rows,snapshot,reference) if args.a730_work or args.win11_install else None
        t = acpi(h,gpu)
        if gpu and name == "six":
            for case in ("missing","short","duplicate","oom","malformed","changing"):
                assert acpi(h,gpu,case) == t
            if args.win11_install:
                cmd = 'msm_drm.dsi_display0=qcom,mdss_dsi_m11a_42_02_0a_dsc_cmd:'
                for arg, want in [(cmd,0x42020a), (cmd+' '+cmd,0), (cmd+'fake',0), ('X'+cmd,0)]:
                    hand, ram, _ = init(tree(banks,extra='chosen { bootargs = "console=tty '+arg+'"; };'))
                    assert ram == spans and struct.unpack('<II',hand[-8:]) == (want,0)
                print('PASS install FDT to KPRF panel hint, malformed/duplicate tokens rejected')
            if args.k9gp:
                assert args.save
                args.save.mkdir(parents=True,exist_ok=True)
                if 'Probe' in Arm(bds).addr:
                    assert 'gMondrianPanelLeaseHobGuid' not in Arm(bds).addr
                    assert any(row[1:3]==(0xae00000,0x95000) for row in rows)
                    no_fdt,ram,_=init(bytes(256),0)
                    report=[]
                    acpi(no_fdt,gpu,probe=('no-fdt',report))
                    (record,accesses,timer),=report
                    assert not accesses and not timer and struct.unpack_from('<III',record,36)==(0,1,0)
                    print('PASS KPRB absent FDT, fallback DDR, no display accesses')
                    for mode,st in [(60,0),(90,0),(120,0),(75,8),('off',2),('zero',3),
                                    ('ones',3),('frozen',6),('still',8),('counter',6),('missing',1),('duplicate',1)]:
                        token='msm_drm.dsi_display0=qcom,mdss_dsi_m11a_42_02_0a_dsc_cmd:'
                        arg=token if mode!='duplicate' else token+' '+token
                        extra='' if mode=='missing' else 'chosen { bootargs = "hidden '+arg+' secret"; };'
                        hand,ram,_=init(tree(banks,extra=extra))
                        out=[]
                        assert ram==spans and acpi(hand,gpu,probe=(mode,out))==t
                        (body,reads,ticks),=out
                        pid,status,hz,f,*dt=struct.unpack_from('<8I',body,36)
                        assert status==st and hz==(0 if st else mode),(mode,status,hz,dt)
                        assert b'secret' not in body and b'hidden' not in body
                        if st==1:assert not pid and not reads
                        else:assert pid==0x42020a and body[172:].rstrip(b'\0')==token.encode()
                        if not st:
                            assert f==19200000 and all(abs(dt0*hz-1000000)<10000 for dt0 in dt)
                            assert len(set(reads))==26
                        assert ticks<=2304960
                        print('PASS KPRB',mode,'status',status,'Hz',hz,'periods',dt,'writes 0')
                elif b'PHOF' in tables[b'SSDT'] and 'gMondrianPanelLeaseHobGuid' in Arm(bds).addr:
                    key='msm_drm.dsi_display0=qcom,mdss_dsi_'
                    def boot(token):
                        blob=tree(banks,extra='chosen { bootargs = "console=tty '+token+'"; };')
                        result,ram,_=init(blob)
                        assert spans==ram
                        return result
                    cmd=key+'m11a_42_02_0a_dsc_cmd:'
                    for token in (cmd+'fake',cmd+' '+cmd,'X'+cmd,key+'unknown'):
                        assert not any(boot(token)[-8:])
                    for token,pid,lines in [('l2s_42_02_0b',0x42020b,3244),('l1_38_0c_0a',0x380c0a,3256),('m11a_42_02_0a',0x42020a,3236)]:
                        hand=boot(key+token+'_dsc_cmd:')
                        assert struct.unpack('<II',hand[-8:])==(pid,0)
                        assert acpi(hand,gpu)==t
                        if pid==0x42020a:
                            for model in ['trace-still','trace-slow']:
                                assert acpi(hand,gpu,trace=model)==t
                            print('PASS KFRM live, frozen and 341.25 ms RD_PTR, zero controller writes')
                        def issue(w,error=None):
                            items=[]
                            assert acpi(hand,gpu,panel=(struct.pack('<14I',*w),error,items))==t
                            return items
                        for hz in (60,90,120):
                            proof=[1,pid,hz,63 if pid==0x42020a else 31,0,115,0x1f5,0x3941,0x180000|19200000//(lines*hz)]+[1000000//hz]*4+[0]
                            if pid==0x42020a:
                                abl=proof.copy()
                                abl[7:9]=[0x3901,0x180064]
                                assert bool(issue(abl))==(hz==60)
                                abl[9:13]=[0]*4
                                assert not issue(abl)
                            grant,sw=issue(proof)
                            if pid==0x42020a and hz==60:(args.save/"synthetic-kpnl.bin").write_bytes(grant)
                            assert grant[:4]==b'KPNL' and not sum(grant)%256 and not sum(sw)%256
                        for err in ('duplicate',b'KPNL',b'SSDT'):
                            assert not issue(proof,err)
                        for j in (0,1,2,3,5,6,7,8,9,10,11,12):
                            bad=proof.copy()
                            bad[j]=0
                            assert not issue(bad)
                    import tempfile
                    with tempfile.TemporaryDirectory() as folder:
                        paths=[]
                        for i,blob in enumerate([tables[b'DSDT'],tables[b'SSDT'],sw]):
                            path=Path(folder)/f'{i}.aml'
                            path.write_bytes(blob)
                            paths.append(path)
                        log=subprocess.check_output(['acpiexec','-b',r'evaluate \_SB.PNL0.PHOF;evaluate \_SB.PNL0._CRS',*paths],stderr=subprocess.STDOUT,text=True)
                        assert [int(n,16) for n in re.findall(r'\[Integer\] = ([0-9A-F]+)',log)]==[1,pid,hz,63],log
                        assert 'Buffer] Length 23' in log and 'failed' not in log.lower(),log
                    print('PASS live FDT 3 IDs, 9 grants, PHOF/CRS, malformed hints, proof rejection and rollback')
                words = [1,0x07030002,511,0x1a2b3c4d,0x8b91a000,8192,2,2,0x30004,0x30008,0x40120,3]
                def inject(w,fail=None):
                    out=[]
                    grant=struct.pack("<12I",*w)
                    if fail=="short":
                        grant=grant[:-8]
                    assert acpi(h,gpu,lease=(grant,fail,out))==t
                    return out
                for i in range(len(words)):
                    bad=words.copy()
                    bad[i]=0
                    assert not inject(bad)
                for index,value in [(11,1),(11,2),(10,0x40130),(3,0xffffffff),(6,16),(7,3)]:
                    bad=words.copy()
                    bad[index]=value
                    assert not inject(bad)
                for failure in ("short","duplicate",b"K9GP",b"SSDT","absent","denied","echo",
                                "busy","stale","gbif","halt","lost","unsupported","stuck",
                                "pending0","pending1","timeout","seal","multiple","gx","late-busy","wedged",
                                "old-owner","prehalt","early-ack","client","floating","overlap",
                                "freeze","lost-arb","release"):
                    assert not inject(words,failure)
                ticket, switch=inject(words)
                assert inject(words,"resume")==[ticket,switch]
                assert ticket[:4]==b"K9GP" and not sum(ticket)%256 and len(ticket)==64
                assert ticket[36:]==struct.pack("<7I",*words[1:8])
                assert switch[:4]==b"SSDT" and not sum(switch)%256
                v["aml"](tables,True,switch)
                v["touch_aml"](v["read_tables"](v["payload"](args.image)[1],True),switch)
                (args.save/"synthetic-k9gp.bin").write_bytes(ticket)
                print("ARM64 BDS lease, client/AXI ACK, freeze, capture and rollback verified")
            if args.win11_install: print("PASS OEM8 only, six invalid captures rejected")
            else: print("ARM64 BDS/WDK OEM7 identical. Six bad captures rejected with unchanged SRAT.")
        assert len(t) == 204 + 40 * len(spans)
        for i, (a, b) in enumerate(spans):
            assert struct.unpack_from("<BBIHQQIIQ", t, 204 + 40 * i) == (1, 40, 0, 0, a, b - a, 0, 1, 0)
        # Compare the fixed CPU, ITS and topology fields to the earlier profile.
        if name in ("six", "template"):
            assert not args.msi16 or (args.win11_install and args.ecam and args.wifi)
            v["affinity"](tables | {b"SRAT": t}, spans, args.msi16)
        if args.save and name in ("six", "template", "reserve", "mondrian"):
            args.save.mkdir(exist_ok=True, parents=True)
            (args.save / f"{name}.srat").write_bytes(t)
        print(f"{name:16} code {code}, {len(spans)} spans, {sum(b-a for a,b in spans)/2**20:.3f} MiB")

    test("six", tree(banks), 1, expected)
    test("merged", tree(merged, size=None), 1, expected)
    test("unsorted", tree(banks[::-1]), 1, expected)
    test("template", Path("Resources/DTBs/mondrian.dtb").read_bytes(), 3, fallback)
    test("12 GiB", tree(merged[:4] + [(0x840000000, 0x240000000)], size=12), 3, fallback)
    test("wrong SKU", tree(banks, size=12), 3, fallback)
    test(
        "two nodes",
        tree(banks, extra='memory@1 { device_type = "memory"; reg = <0 0 0 0x1000>; };'),
        3,
        fallback,
    )
    test("same size hole", tree(banks[:-1] + [(0x970000000, 0x200000000)]), 3, fallback)
    test("missing", tree(banks[:5]), 3, fallback)
    test("duplicate", tree(banks[:-1] + [banks[4]]), 3, fallback)
    test("misplaced", tree([(0x100000000, banks[0][1])] + banks[1:]), 3, fallback)
    test("wrap", tree(banks + [(0xFFFFFFFFFFFFF000, 0x1000)]), 3, fallback)
    test("staging bound", tree(banks), 2, fallback, 0xB7FFFFF8)
    test("bad pointer", tree(banks), 2, fallback, 0xDEADBEEF)
    test("bad DTB", bytes(256), 2, fallback)
    test(
        "restricted",
        tree(banks, extra="chosen { linux,usable-memory-range = <0 0 0 0x1000>; };"),
        4,
        fallback,
    )
    reserved = "reserved-memory { #address-cells=<2>; #size-cells=<2>; ranges; test@a69b78000 { reg=<0xa 0x69b78000 0 0x3000>; no-map; }; };"
    header = "/memreserve/ 0x840000008 0x100;"
    carve = expected[:-1] + [(0x840001000, 0xA69B78000), (0xA69B7B000, 0xB80000000)]
    test("reserve", tree(banks, reserved, header), 1, carve)
    test("bad reserve", tree(banks, reserved.replace("0 0x3000", "0")), 4, fallback)

    # These addressless placeholders independently triggered the code 4
    # fallback in the original image (sm8450-mainline/fdt 3e34760).
    def vendor(children):
        return tree(
            banks, "reserved-memory { #address-cells=<2>; #size-cells=<2>; ranges; " + children + " };"
        )

    trust_name = "trust_ui_vm_region@e0b00000"
    trust = trust_name + " { no-map; };"
    log = """ramoops_region {
        compatible = "ramoops"; alloc-ranges = <0 0 0xffffffff 0xffffffff>; mem-type = <2>;
    };"""
    fixed = "ramoops@0xa7000000 { reg = <0 0xa7000000 0 0x400000>; };"
    test("trust", vendor(trust), 1, expected, markers=1)
    test("ramoops", vendor(log), 1, expected, markers=2)
    test("mondrian", vendor(trust + log + fixed), 1, expected, markers=3)
    tagged = (log + trust).replace("};", "phandle=<8>; };", 1).replace("no-map;", "no-map; phandle=<9>;")
    test("handles", vendor(tagged), 1, expected, markers=3)
    test("pool", vendor("pool { size = <0 0x1000000>; };"), 1, expected)
    test("empty pool", vendor("pool { size = <0 0>; };"), 4, fallback, rejected="pool")
    test(
        "wrong name",
        vendor(trust.replace("e0b0", "e0c0")),
        4,
        fallback,
        rejected=trust_name.replace("e0b0", "e0c0"),
    )
    test("no flag", vendor(trust.replace("no-map;", "")), 4, fallback, rejected=trust_name)
    test("extra field", vendor(trust.replace("no-map;", "no-map; foo;")), 4, fallback, rejected=trust_name)
    test(
        "bad size",
        vendor(trust.replace("no-map;", "no-map; size=<8>;")),
        4,
        fallback,
        rejected=trust_name,
    )
    test(
        "bad reg",
        vendor(log.replace("mem-type", "reg=<0 0>; mem-type")),
        4,
        fallback,
        rejected="ramoops_region",
    )
    test("bad range", vendor(log.replace("0xffffffff", "0x1000")), 4, fallback, rejected="ramoops_region")
    test("bad type", vendor(log.replace("<2>", "<1>")), 4, fallback, rejected="ramoops_region")
    test(
        "unknown",
        vendor(trust + log + "unknown { no-map; };"),
        4,
        fallback,
        markers=3,
        rejected="unknown",
    )
    test("long name", vendor("z" * 60 + " { no-map; };"), 4, fallback, rejected="z" * 43)
    # A reg still takes precedence. Carve it out even on a known name.
    placed = log.replace("mem-type", "reg=<0xa 0x69b78000 0 0x3000>; mem-type")
    hole = expected[:-1] + [(0x840000000, 0xA69B78000), (0xA69B7B000, 0xB80000000)]
    test("placed log", vendor(trust + placed), 1, hole, markers=1)
    test(
        "map too big",
        tree(banks, header="".join(f"/memreserve/ {0x850000000+i*8192} 4096;\n" for i in range(45))),
        4,
        fallback,
    )
    print("DDR16 linked SEC, SRAT and physical SMBIOS bank checks passed.")


if __name__ == "__main__":
    run_tests()
