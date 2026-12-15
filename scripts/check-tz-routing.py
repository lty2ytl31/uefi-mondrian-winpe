# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline HYP service classification. No image execution."""
import hashlib
import re
import struct
import sys
import zipfile
from pathlib import Path


def pinned(data, digest):
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError("unreviewed input")
    return data


archive, tree = map(Path, sys.argv[1:])
with zipfile.ZipFile(archive) as z:
    hyp = pinned(z.read("firmware-update/hyp.img"),
                 "b6b8f78583d9047faa130e75f1c3ab2cf5682f1fb2585bbbf52d81305addc434")
    tz = pinned(z.read("firmware-update/tz.img"),
                "ddddf0681a173e3bcfd0726370f3e4ef038f196c06fb8063a178c90919a8a2e3")
header = pinned((tree/"qcom_scm.h").read_bytes(),
                "e5937a17ce65773d9aa52973b65edfad8cbe4ce24525808641911765ad58fb3b")
defs = {k.decode(): int(v, 16) for k, v in re.findall(
    rb"#define\s+QCOM_SCM_(\w+)\s+(0x[\da-fA-F]+)", header)}


def decode(offset, opcode, reg):
    word, = struct.unpack_from("<I", hyp, 4096 + offset)
    if word & 0xffe0001f != opcode | reg:
        raise ValueError("unexpected instruction")
    return (word >> 5) & 65535


for lo, hi, reg, service, command in [
    (0x3c344, 0x3c358, 21, "BOOT", "BOOT_SET_REMOTE_STATE"),
    (0x3c258, 0x3c268, 20, "PIL", "PIL_PAS_SHUTDOWN"),
]:
    pair = decode(lo, 0x52800000, reg)
    owner = decode(hi, 0x72a00000, reg)
    key = divmod(pair, 256)
    if owner != 0x200 or key != (defs["SVC_" + service], defs[command]):
        raise ValueError("service mismatch")
    if key == (defs["SVC_PIL"], defs["PIL_PAS_MSS_RESET"]):
        raise ValueError("MSS alias")
    hits = []
    for flags in range(4):
        pattern = struct.pack("<I", flags << 30 | owner << 16 | pair)
        hits.extend(m.start() for m in re.finditer(re.escape(pattern), tz))
    print(command, "aligned TZ literals", sum(i % 4 == 0 for i in hits),
          "unaligned", sum(i % 4 != 0 for i in hits))
print("HYP request classification only. No TZ handler or authority inferred.")
