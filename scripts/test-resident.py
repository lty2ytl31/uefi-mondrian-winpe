# SPDX-License-Identifier: BSD-2-Clause-Patent
import sys
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_PC

code = Path(sys.argv[1]).read_bytes()
# Pin has no fence yet. All subsequent phases require a nonzero fence.
faults = [10*a+f for a in range(1,5) for f in range(1,8)] + [38, 48]
faults += [base+a for base in (100,110,130) for a in range(1,5)]
faults += [122,123,124,143,144]
faults += list(range(61,69)) + [106,116,126,136,146]
for mode in [0] + faults:
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(0x10000, 0x40000)
    cpu.mem_write(0x10000, code)
    cpu.reg_write(UC_ARM64_REG_SP, 0x50000)
    cpu.reg_write(UC_ARM64_REG_LR, 0x40000)
    cpu.reg_write(UC_ARM64_REG_X0, mode)
    cpu.emu_start(0x10000, 0x40000, count=100000)
    assert cpu.reg_read(UC_ARM64_REG_PC) == 0x40000
    assert not cpu.reg_read(UC_ARM64_REG_X0), (mode, cpu.reg_read(UC_ARM64_REG_X0))
print(f"PASS ARM64 resident adapter: 1 nominal + {len(faults)} receipt faults, simulated backend")
