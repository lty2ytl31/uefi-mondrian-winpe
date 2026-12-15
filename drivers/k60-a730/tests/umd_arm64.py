# SPDX-License-Identifier: GPL-2.0-only
"""ARM64 UMD lifecycle, runtime-owned storage and adapter slot accounting."""
from pathlib import Path
from struct import pack, unpack
import sys
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_PC, UC_ARM64_REG_LR, UC_ARM64_REG_SP

if not __debug__:
    raise RuntimeError('assertions required')
pe = pefile.PE(str(Path(sys.argv[1]) / 'K60UmdArm64.dll'))
oh = pe.OPTIONAL_HEADER
assert pe.FILE_HEADER.Machine == 0xaa64 and pe.FILE_HEADER.Characteristics & 0x2000
assert oh.CheckSum == pe.generate_checksum() != 0
assert not hasattr(pe, 'DIRECTORY_ENTRY_IMPORT')
exports = {x.name: oh.ImageBase+x.address for x in pe.DIRECTORY_ENTRY_EXPORT.symbols}
assert set(exports) == {b'OpenAdapter', b'OpenAdapter10_2'}
u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
u.mem_map(oh.ImageBase, oh.SizeOfImage)
u.mem_write(oh.ImageBase, pe.get_memory_mapped_image())
u.mem_map(0x100000, 0x20000)
op, funcs, arg, device, table, data = range(0x100000, 0x106000, 4096)
stop = 0x11fff0
version = 0xa0001

def put(addr, fmt, *values):
    u.mem_write(addr, pack('<'+fmt, *values))

def read(addr, size=8):
    return int.from_bytes(u.mem_read(addr, size), 'little')

def call(pc, *args):
    assert oh.ImageBase <= pc < oh.ImageBase+oh.SizeOfImage
    for i, x in enumerate(args):
        u.reg_write(UC_ARM64_REG_X0+i, x)
    u.reg_write(UC_ARM64_REG_SP, stop-128)
    u.reg_write(UC_ARM64_REG_LR, stop)
    u.emu_start(pc, stop, count=50000)
    assert u.reg_read(UC_ARM64_REG_PC) == stop
    return u.reg_read(UC_ARM64_REG_X0) & 0xffffffff

open10 = exports[b'OpenAdapter10_2']
assert call(open10, 0) and call(open10, op)
put(op, 'QQIIQQ', 1, 0, version, 0, 0, funcs)
assert not call(open10, op)
h = read(op+8)
size, create, close, versions, caps = unpack('<5Q', u.mem_read(funcs, 40))
assert not call(versions, h, data, 0) and read(data, 4) == 1
assert not call(versions, h, data, data+8) and read(data+12, 4) == version
put(arg, 'I4xQQI', 128, 0, data, 3)
assert call(caps, h, arg)
put(arg+24, 'I', 4)
assert not call(caps, h, arg) and not read(data, 4)
put(arg, 'III', version, 0, 0)
assert call(size, h, arg) == 8
put(arg, 'QIIQQQ', 1, version, 0, 0, table, 0)
assert call(create, h, arg)
put(arg+32, 'Q', device)
put(device+8, 'Q', 0x12345678)
assert not call(create, h, arg) and read(device) == h
assert call(close, h)
put(data, 'I', 0xffffffff)
call(read(table+760), device, 87, data)
assert not read(data, 4)
call(read(table+792), device)
assert read(device+8) == 0x12345678 and not read(device)
assert not call(close, h) and call(close, h)
for _ in range(2):
    handles = set()
    for i in range(16):
        assert not call(open10, op)
        handles.add(read(op+8))
    assert len(handles) == 16 and call(open10, op)
    for adapter in handles:
        assert not call(close, adapter)
        assert not read(adapter, 4)
put(op, 'QIIQQI', 1, 0, 0, 0, funcs, 0)
assert not call(exports[b'OpenAdapter'], op)
assert call(read(funcs+8), read(op), arg)
assert not call(read(funcs+16), read(op))
assert not read(read(op), 4)
print('PASS OpenAdapter10_2 -> CalcPrivateDeviceSize -> CreateDevice -> DestroyDevice -> CloseAdapter')
print(f'PASS GetCaps, CheckFormatSupport, legacy OpenAdapter, 2x16 slots, 0 leaks (checksum={oh.CheckSum:#x})')
