# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the WDK ARM64 reference present object in an isolated image."""
import sys
import struct
import pefile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_PC

pe = pefile.PE(sys.argv[1])
base = pe.OPTIONAL_HEADER.ImageBase
entry = base + pe.DIRECTORY_ENTRY_EXPORT.symbols[0].address
cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
cpu.mem_map(base, 0x10000)
cpu.mem_write(base, pe.get_memory_mapped_image())
cpu.mem_map(0x10000, 0x20000)
put = cpu.mem_write
pack = struct.pack
src, dst, move, dirty = 0x12000, 0x14000, 0x16000, 0x17000
put(src, pack('<10I', 1,2,3,4,99,5,6,7,8,99))
put(move, pack('<6i', 1,0,0,0,2,2))
for rot in range(1,5):
    for mode in ('normal','short','bad','pitch','no_rotate','empty','no_moves'):
        matrix = [[1,2,0,0],[5,6,7,8]]
        for _ in range(0 if mode=='no_rotate' else rot-1):
            matrix = list(zip(*matrix))[::-1]
        w, h = len(matrix[0]), len(matrix)
        size = (w+1)*4*h
        put(dst, bytes(128))
        put(dirty, pack('<4i', 2,1,5 if mode=='bad' else 4,2))
        put(0x10000, pack('<QQ4I', dst,size-(mode=='short'),w,h,4*(w+1),rot))
        put(0x11000, pack('<I4xQ4IQI4xQQ',0,src,4,12 if mode=='pitch' else 20,
                          mode!='no_rotate',mode!='empty',0 if mode=='no_moves' else move,
                          mode!='empty',dirty,0))
        for reg, value in [(UC_ARM64_REG_SP,0x30000),(UC_ARM64_REG_LR,0x20000),
                           (UC_ARM64_REG_X0,0x10000),(UC_ARM64_REG_X1,0x11000)]:
            cpu.reg_write(reg,value)
        cpu.emu_start(entry,0x20000,count=100000)
        assert cpu.reg_read(UC_ARM64_REG_PC)==0x20000
        ok = mode in ('normal','empty','no_rotate')
        assert cpu.reg_read(UC_ARM64_REG_X0)==(0 if ok else 0xc000000d), (rot,mode)
        expected = b''.join(pack('<'+'I'*w+'I',*row,0) for row in matrix)
        if not ok or mode=='empty':
            expected = b''
        assert cpu.mem_read(dst,128)==expected.ljust(128,b'\0'), (rot,mode)
print("PASS 28 ARM64 desktop reference cases; no GPU or Windows display binding")
