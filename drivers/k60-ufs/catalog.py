#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Create a SHA256 catalog using the project's existing DER encoder."""
from datetime import datetime, timezone
from hashlib import sha256
from pathlib import Path
import importlib.util
import sys
import uuid

path = Path(__file__).resolve().parents[1]/'k60-a730/install/catalog.py'
spec = importlib.util.spec_from_file_location("k60_pkcs7", path)
p = importlib.util.module_from_spec(spec)
spec.loader.exec_module(p)


def catalog(src):
    inf = (src/'K60Ufs.inf').read_bytes()
    objects = {'K60Ufs.inf': sha256(inf).digest(),
               'K60Ufs.sys': p.authenticode((src/'K60Ufs.sys').read_bytes())}
    members = [p.member(k,v) for k,v in sorted(objects.items(),key=lambda v:v[1])]
    attrs = [('OS','_v100_ARM64_RS3'), ('HWID1',r'acpi\k60u0001'),
             ('HWID2',r'pci\ven_1b36&dev_0013')]
    extensions = [p.seq(p.oid(p.MS+'12.2.1'),p.octets(p.name_value(k,v))) for k,v in attrs]
    ctl = p.seq(p.seq(p.oid(p.MS+'12.1.1')),p.octets(uuid.uuid4().bytes_le),
                p.core.UTCTime(datetime.now(timezone.utc)).dump(),
                p.seq(p.oid(p.MS+'12.1.3'),p.core.Null().dump()),p.seq(*members),
                p.der(0xa0,p.seq(*extensions)))
    signed = p.seq(p.core.Integer(1).dump(),p.der(0x31,p.SHA256),
                   p.seq(p.oid(p.MS+'10.1'),p.der(0xa0,ctl)),p.der(0x31))
    return p.seq(p.oid('1.2.840.113549.1.7.2'),p.der(0xa0,signed))


if __name__ == '__main__':
    Path(sys.argv[2]).write_bytes(catalog(Path(sys.argv[1])))
