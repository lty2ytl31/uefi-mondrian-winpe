#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Audit all signed CTL members. osslsigncode cannot open INF as an input."""
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
from asn1crypto import cms,core
from catalog import authenticode

if not __debug__:
    sys.exit("assertions required")
j = Path(sys.argv[1])/'pe-install'
directory = j/'package'
cert = (directory/'K60Test.cer').read_bytes()
cat = directory/'K60A730.cat'
image = directory/'K60A730.sys'
board = directory/'K60Board.sys'
inf = (directory/'K60A730.inf').read_bytes()
assert inf.startswith(b'\xff\xfe')
rows = inf.decode('utf-16').splitlines()
assert rows.count(r'%Device%=Install,ACPI\K60G0730') == 1
assert sum('ACPI\\' in line for line in rows) == 1
for field in ['KmdfLibraryVersion=1.15','Class=System','StartType=3',
              'CatalogFile=K60A730.cat',r'ServiceBinary=%13%\K60A730.sys']:
    assert field in rows
assert set(directory.iterdir()) == {directory/n for n in
    ('K60A730.sys','K60Board.sys','K60A730.inf','K60A730.cat','K60Test.cer')}
pem = subprocess.check_output(['openssl','x509','-inform','DER','-in',directory/'K60Test.cer'])
assert pem == (j/'keys/test.pem').read_bytes()
for args in (['-in',image],['-in',board],['-catalog',cat,'-in',board],['-in',cat],['-catalog',cat,'-in',image]):
    subprocess.run(['osslsigncode','verify','-CAfile',j/'keys/test.pem',*args],
                   check=True,stdout=subprocess.DEVNULL)
signed = cms.ContentInfo.load(cat.read_bytes(),strict=True)['content']
assert len(signed['certificates']) == 1 and signed['certificates'][0].dump() == cert
ctl = signed['encap_content_info']['content'].parsed
assert ctl[0][0].native == '1.3.6.1.4.1.311.12.1.1'
assert ctl[3][0].native == '1.3.6.1.4.1.311.12.1.3'
members = {}
for entry in core.SequenceOf.load(ctl[4].dump(),spec=core.Sequence):
    attrs = {}
    digest = kind = None
    for pair in core.SetOf.load(entry[1].dump(),spec=core.Sequence):
        oid = pair[0].native
        if oid == '1.3.6.1.4.1.311.12.2.3':
            kind = pair[1].contents
            continue
        value = core.SetOf.load(pair[1].dump(),spec=core.Sequence)[0]
        if oid == '1.3.6.1.4.1.311.12.2.1':
            attrs[value[0].native] = value[2].native.decode('utf-16le').rstrip('\0')
        elif oid == '1.3.6.1.4.1.311.2.1.4':
            assert value[1][0][0].native == '2.16.840.1.101.3.4.2.1'
            digest = value[1][1].native
    name = attrs['File']
    assert attrs['OSAttr'] == '2:10.0' and name not in members
    assert kind == (b'\x80\0' if name.endswith('.sys') else b'\x82\0')
    assert entry[0].native == digest
    members[name] = digest
assert members == {'k60a730.inf':sha256(inf).digest(),'k60a730.sys':authenticode(image.read_bytes()),
                   'k60board.sys':authenticode(board.read_bytes())}
print('Local test signatures and all three SHA-256 CTL members verified. Windows trust not evaluated.')
