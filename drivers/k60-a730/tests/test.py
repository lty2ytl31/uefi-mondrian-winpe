#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Execute AArch64 routines in isolation. No Windows loader, GPU or KMD."""
import hashlib
from boot import check_boot
from pathlib import Path
from struct import pack, unpack
import sys
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X0, UC_ARM64_REG_LR as LR
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_SP as SP

work = Path(sys.argv[1])
if not __debug__:
    sys.exit("assertions must be enabled")
base = 0x2000000
stop = base + 0x1fff00

class Arm64:
    def __init__(self, file):
        image = pefile.PE(str(file), fast_load=True)
        image.parse_data_directories(directories=[0, 1])
        assert image.FILE_HEADER.Machine == 0xaa64
        self.exports = {i.name.decode(): image.OPTIONAL_HEADER.ImageBase + i.address
                        for i in image.DIRECTORY_ENTRY_EXPORT.symbols}
        u = self.u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        u.mem_map(image.OPTIONAL_HEADER.ImageBase, image.OPTIONAL_HEADER.SizeOfImage)
        u.mem_write(image.OPTIONAL_HEADER.ImageBase, bytes(image.get_memory_mapped_image()))
        u.mem_map(base, 0x200000)
        self.calls = {}
        for dll in image.DIRECTORY_ENTRY_IMPORT:
            for f in dll.imports:
                addr = base + 0x100000 + 4 * len(self.calls)
                self.calls[addr] = f.name.decode()
                u.mem_write(f.address, pack('<Q', addr))
                u.mem_write(addr, pack('<I', 0xd65f03c0))  # ret
        u.hook_add(UC_HOOK_CODE, self.external, begin=base+0x100000, end=base+0x110000)

    def external(self, u, addr, size, _):
        name = self.calls[addr]
        a, b, n, d, e, f, g = [u.reg_read(X0+i) for i in range(7)]
        if name == "memset":
            u.mem_write(a, bytes([b & 255])*n)
            ret = a
        elif name == "memcpy":
            u.mem_write(a, bytes(u.mem_read(b, n)))
            ret = a
        elif name == "BCryptHash":
            assert not b and not n and g == 32 and e <= 1024*1024
            u.mem_write(f, hashlib.sha256(u.mem_read(d, e)).digest())
            ret = 0
        elif name == "RtlCompareMemory":
            ret = n if u.mem_read(a, n) == u.mem_read(b, n) else 0
        elif name == "strcmp":
            def string(p):
                return bytes(u.mem_read(p, 128)).split(b'\0', 1)[0]
            ret = (string(a) > string(b)) - (string(a) < string(b))
        else:
            raise RuntimeError(f"unimplemented OS call {name}")
        u.reg_write(X0, ret)

    def call(self, name, *args):
        u = self.u
        for i, v in enumerate(args):
            u.reg_write(X0 + i, v)
        u.reg_write(SP, stop - 4096)
        u.reg_write(LR, stop)
        u.emu_start(self.exports[name], stop, count=4000000)
        assert u.reg_read(PC) == stop
        return u.reg_read(X0)

icd = Arm64(work/'artifacts/vulkan_freedreno.dll')
negotiate = 'vk_icdNegotiateLoaderICDInterfaceVersion'
for v in [99, 7, 5, 2]:
    icd.u.mem_write(base, pack('<I', v))
    assert icd.call(negotiate, base) == 0
    level, = unpack('<I', icd.u.mem_read(base, 4))
    assert 2 <= level <= min(7, v)
    print(f'ICD negotiation {v} -> {level}')
for proc in ['vkCreateInstance', 'vkEnumerateInstanceExtensionProperties', negotiate,
             'vk_icdGetPhysicalDeviceProcAddr', 'vkNoSuchK60Function']:
    icd.u.mem_write(base, proc.encode()+b'\0')
    result = icd.call('vk_icdGetInstanceProcAddr', 0, base)
    assert bool(result) == ('NoSuch' not in proc)
    if proc in icd.exports:
        assert result == icd.exports[proc]
print('ICD global procedure resolution passed')
k = Arm64(work/'checks/fixture.dll')
for i, mask in enumerate([0x5f8, 0, 1, 0x7ff, 0x400, 8, 0x100]):
    assert k.call('fixture_resources', i) == mask
print('WDK translated descriptors passed. Current ACPI missing mask 0x5f8')
if '--acpi' in sys.argv:
    for name,expected in [('WinPeGpu',0x5f8),('GpuResources',0)]:
        raw = (work/'checks/acpi'/(name+'.map')).read_bytes()
        count,irqs = unpack('<II',raw[:8])
        assert len(raw) == 8 + count*16
        k.u.mem_write(base,raw[8:])
        mask = k.call('fixture_map',base,count,irqs)
        assert mask == expected
        print(f'{name} compiled AML mask {mask:#x} (range and interrupt count only)')
for name, ok in [('ACPI\\K60G0730', 1), ('HKLM\\Enum\\acpi\\k60g0730\\0', 1),
                 ('PCI\\K60G0730', 0), ('ACPI\\QCOM0740', 0), ('ACPI\\K60G07300', 0),
                 ('XACPI\\K60G0730', 0), ('', 0)]:
    k.u.mem_write(base, (name+'\0').encode('utf-16le'))
    assert k.call('fixture_id', base, len(name)+1) == ok
    assert not k.call('fixture_id', base, len(name))
print('PnP matching and truncation passed')

def query(nr=0x40, size=24, pipe=16, param=3, mode=1, length=1040, extra=0, good=True):
    data = pack('<IIIIIIQII', 0x55504754, nr, size, 0xffffffff, pipe, param, 0, extra, 0)
    data = data.ljust(1040, b'\x55')
    k.u.mem_write(base, data)
    result = k.call('fixture_escape', base, length, mode)
    packet = k.u.mem_read(base, 1040)
    if good:
        assert result == 0 and packet[12:16] == bytes(4)
        return packet[16:16+size]
    assert result != 0 and data == packet

assert unpack('<III16s', query(nr=4096, size=28)) == (1,6,0,b'msm'.ljust(16,b'\0'))
for param, expected in [(1,730),(2,2097152),(3,0x07030002),(6,0),(16,16)]:
    assert unpack('<IIQII', query(param=param)) == (16,param,expected,0,0)
for args in [dict(mode=m) for m in (0,2,3,4,5)] + [
        dict(size=23),dict(length=40),dict(extra=8),dict(nr=0x41),dict(nr=4096),
        dict(nr=0x46),dict(size=1025),dict(pipe=0),dict(param=0x99)]:
    query(**args, good=False)
print('WDDM scalar escape ABI passed, including 14 negative cases')
files = ['a730_sqe.fw','gmu_gen70000.bin','a730_zap.mdt','a730_zap.b00','a730_zap.b01','a730_zap.b02']
buf = [(work/'firmware'/n).read_bytes() for n in files]
for i, blob in enumerate(buf):
    ptr = base + 0x10000 + 0x20000*i
    k.u.mem_write(base + 16*i, pack('<QQ', ptr, len(blob)))
    k.u.mem_write(ptr, blob)
for trusted in [0, 1]:
    assert k.call('fixture_firmware', base, trusted) == 1
for i, blob in enumerate(buf):
    ptr = base + 0x10000 + 0x20000*i
    k.u.mem_write(ptr+len(blob)-1, bytes([blob[-1]^1]))
    assert not k.call('fixture_firmware', base, 1)
    k.u.mem_write(ptr+len(blob)-1, blob[-1:])
    for size in [0, 15, len(blob)-1, 2**63]:
        k.u.mem_write(base+16*i+8, pack('<Q', size))
        assert not k.call('fixture_firmware', base, 0)
    k.u.mem_write(base+16*i+8, pack('<Q', len(blob)))
for offset, value in [(4,0xffffffff),(16,0),(16*11,0xfffffff0),(16*11+4,0),
                      (16*12+476,0x3000),(16*12+480,0x100000),(len(buf[1])-20,0)]:
    ptr = base+0x30000+offset
    k.u.mem_write(ptr, pack('<I', value))
    assert not k.call('fixture_firmware', base, 0)
    k.u.mem_write(ptr, buf[1][offset:offset+4])
assert k.call('fixture_firmware', base, 1) == 1
assert buf[5][288:336] == hashlib.sha384(buf[3]).digest()
assert buf[5][336:384] == hashlib.sha384(buf[4]).digest()
print('SQE, GMU and ZAP passed. 37 mutations rejected. SHA384 entries match.')
arena = base + 0xc0000
assert ptr + len(buf[-1]) <= arena and arena + 0x34000 <= base + 0x100000
k.u.mem_write(arena, b'\x9f' * 0x34000)
assert not k.call('fixture_stage', base, arena+1, 0x34000)
assert not k.call('fixture_stage', base, arena, 0x32fff)
assert k.u.mem_read(arena, 0x34000) == b'\x9f' * 0x34000
assert k.call('fixture_stage', base, arena, 0x34000) == 0x33000
start = 13 * 16 + 476
assert k.u.mem_read(arena, 56492) == buf[1][start:start+56492]
assert k.u.mem_read(arena+56492, 0x33000-56492) == bytes(0x33000-56492)
assert k.u.mem_read(arena+0x33000, 4096) == b'\x9f' * 4096
assert not k.call('fixture_hfi', arena)
print('GMU cold staging 51 pages, 3 TCM segments and HFI v2 wrap/full/bounds passed.')
check_boot(k, base + 0x50000)
for mode in range(1,8):
    k.u.mem_write(base, b'!'*48)
    assert k.call('fixture_caps', base, mode) != 0
    assert k.u.mem_read(base,48) == b'!'*48

if '--graphics' in sys.argv:
    for version, entry in [(11,'OpenAdapter10_2'),(12,'OpenAdapter12')]:
        ddi = Arm64(work/f'artifacts/k60_d3d{version}umd.dll')
        assert ddi.call(entry, 0) == 0x80070057
        fields = [1,0,base+0x1000,base+0x2000]
        if version == 11: fields.insert(2,0)  # D3D10DDI interface and version
        ddi.u.mem_write(base,pack('<'+'Q'*len(fields),*fields))
        assert ddi.call(entry,base) == 0x887a0004
        callback = base+0x3000
        ddi.u.mem_write(base+0x1000,pack('<Q',callback))
        ddi.u.mem_write(callback,pack('<I',0xd65f03c0))
        calls = []
        def caps(u, address, size, data):
            assert u.reg_read(X0) == 1
            dst,n = unpack('<QI',u.mem_read(u.reg_read(X0+1),12))
            assert n == 48
            calls.append(n)
            u.mem_write(dst,reply)
            u.reg_write(X0,0)
        ddi.u.hook_add(UC_HOOK_CODE, caps, begin=callback, end=callback)
        # Valid packet for the other API only. Never create a fictitious GPU.
        assert k.call('fixture_caps',base,8 if version==11 else 0) == 0
        wrong_api = bytes(k.u.mem_read(base,48))
        for reply in [bytes(48), wrong_api, pack('<I',0x55504754)+bytes(44)]:
            assert ddi.call(entry,base) == 0x887a0004
            assert ddi.u.mem_read(base+8,8) == bytes(8)
        assert len(calls) == 3
        print(entry, 'rejected absent, empty, wrong API and foreign driver responses')
print('Offline only. WDK system calls substituted. No GPU initialization or rendering.')
