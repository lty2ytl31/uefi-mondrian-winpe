# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read only the reviewed TZ ELF. Do not load or execute any firmware."""
import hashlib
import struct
import sys
import zipfile


def require(value, why):
    if not value:
        raise ValueError(why)


with zipfile.ZipFile(sys.argv[1]) as archive:
    data = archive.read("firmware-update/tz.img")
require(hashlib.sha256(data).hexdigest() ==
        "ddddf0681a173e3bcfd0726370f3e4ef038f196c06fb8063a178c90919a8a2e3",
        "unreviewed TZ")
segments = []
for kind, flags, offset, va, _, size, *_ in struct.iter_unpack(
        "<II6Q", data[64:64+35*56]):
    if kind == 1:
        segments.append((va, va+size, offset))


def read(addr, fmt="I"):
    for start, end, base in segments:
        if start <= addr and addr+struct.calcsize("<"+fmt) <= end:
            return struct.unpack_from("<"+fmt, data, base+addr-start)[0]
    raise ValueError("not file backed")


def call(pc):
    op = read(pc)
    require(op >> 26 == 0x25, "expected direct call")
    return pc + (((op & 0x3ffffff) ^ 0x2000000) - 0x2000000)*4


# Both switch arms use unsigned halfword offsets in instruction units.
boot = 0x1c0a6074 + 4*read(0x1c15d698 + 2*(10-7), "H")
shutdown = 0x1c0a5e30 + 4*read(0x1c15d6b2 + 2*(6-1), "H")
require(boot == 0x1c0a7580 and read(boot+4) == 0xd65f03c0, "default return")
require(shutdown == 0x1c0a69e0, "shutdown case")
require(call(0x1c0601c8) == 0x1c05e248, "shutdown wrapper")
require([call(x) for x in (0x1c05e2b0, 0x1c05e2b8, 0x1c05e2c4)] ==
        [0x14683144, 0x1c05e310, 0x14683210], "lock/body/unlock")
count = read(0x1c15af5c)
ids = [read(0x1c179500 + n*0x498 + 0x440) for n in range(count)]
require(count == 19 and ids.count(13) == 1, "PAS13 descriptor")
require(all(read(0x1c1974b8 + n*8, "Q") == 0 for n in range(39)),
        "unexpected file-backed slots")
print("PASS reviewed selector: remote state default, shutdown descriptor")
print("PASS one PAS13 record in 19; 39 zero slots before runtime setup")
print("PASS shutdown lock / body / unlock; no runtime grant inferred")
