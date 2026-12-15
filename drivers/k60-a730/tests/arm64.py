#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Execute AArch64 routines in isolation. No Windows loader, GPU or KMD."""
import hashlib
from struct import pack
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X0, UC_ARM64_REG_LR as LR
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_SP as SP

base = 0x2000000
stop = base + 0x1fff00

class Arm64:
    limit = 4000000

    def __init__(self, file, shared=None):
        image = pefile.PE(str(file), fast_load=True)
        image.parse_data_directories(directories=[0, 1])
        assert image.FILE_HEADER.Machine == 0xaa64
        self.exports = {i.name.decode(): image.OPTIONAL_HEADER.ImageBase + i.address
                        for i in image.DIRECTORY_ENTRY_EXPORT.symbols} if hasattr(image,"DIRECTORY_ENTRY_EXPORT") else {}
        u = self.u = shared or Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        u.mem_map(image.OPTIONAL_HEADER.ImageBase, image.OPTIONAL_HEADER.SizeOfImage)
        u.mem_write(image.OPTIONAL_HEADER.ImageBase, bytes(image.get_memory_mapped_image()))
        if shared is None: u.mem_map(base, 0x200000)
        self.stubs=base+(0x120000 if shared else 0x100000)
        self.calls = {}
        for dll in image.DIRECTORY_ENTRY_IMPORT:
            for f in dll.imports:
                addr = self.stubs + 4 * len(self.calls)
                self.calls[addr] = f.name.decode()
                u.mem_write(f.address, pack('<Q', addr))
                u.mem_write(addr, pack('<I', 0xd65f03c0))  # ret
        u.hook_add(UC_HOOK_CODE, self.external, begin=self.stubs, end=self.stubs+0x10000)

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
        u.emu_start(self.exports[name], stop, count=self.limit)
        assert u.reg_read(PC) == stop
        return u.reg_read(X0)
