#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Offline audit of signed K60Panel driver package, CTL members, PE flags, imports, and INF conflicts."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
import pefile
from asn1crypto import cms, core

root = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(root / 'install'))
from catalog import authenticode

if not __debug__:
    sys.exit('assertions required')

pkg = Path(sys.argv[1])
keys = Path(sys.argv[2])
pe_dir = Path(sys.argv[3]) if len(sys.argv) > 3 else None
pem_path = keys / 'test.pem'
cert = (pkg / 'K60Test.cer').read_bytes()
cat = pkg / 'K60Panel.cat'
image = pkg / 'K60Panel.sys'
inf_bytes = (pkg / 'K60Panel.inf').read_bytes()

assert set(pkg.iterdir()) <= {pkg / n for n in ('K60Panel.sys', 'K60Panel.inf', 'K60Panel.cat', 'K60Test.cer', 'SHA256SUMS')}
assert inf_bytes.startswith(b'\xff\xfe'), 'INF must be UTF-16LE with BOM'
rows = inf_bytes.decode('utf-16').splitlines()
assert rows.count(r'%Device%=Install,ACPI\K60P1440') == 1
assert sum('ACPI\\' in line for line in rows) == 1
for field in (
    'Class=Display',
    'ClassGuid={4d36e968-e325-11ce-bfc1-08002be10318}',
    'FeatureScore=F9',
    'CatalogFile=K60Panel.cat',
    'AddService=K60Panel,0x00000002,DriverService',
    'ServiceType=1',
    'StartType=3',
    'ErrorControl=0',
    r'ServiceBinary=%13%\K60Panel.sys',
):
    assert field in rows, f'missing INF field: {field}'
assert not any('KmdfService' in line for line in rows), 'WDDM Display-Only INF must not declare KmdfService'

# Cross-check all sibling driver INFs for HWID or service collisions.
drivers_root = root.parent
other_services, other_hwids = set(), set()
for other in sorted(drivers_root.rglob('*.inf')):
    if other.resolve() == (root / 'kmd/K60Panel.inf').resolve():
        continue
    txt = other.read_text(encoding='utf-8', errors='ignore')
    for m in re.finditer(r'(?i)^\s*AddService\s*=\s*([^,\s]+)', txt, re.M):
        other_services.add(m.group(1).lower())
    for m in re.finditer(r'(?i)ACPI\\[A-Z0-9_]+', txt):
        other_hwids.add(m.group(0).lower())
assert 'k60panel' not in other_services, f'service collision: {other_services}'
assert r'acpi\k60p1440' not in other_hwids, f'HWID collision: {other_hwids}'

# PE header and Authenticode checks.
pe = pefile.PE(str(image))
oh = pe.OPTIONAL_HEADER
assert pe.FILE_HEADER.Machine == 0xaa64
assert (oh.Subsystem, oh.MajorSubsystemVersion, oh.MinorSubsystemVersion) == (1, 10, 0)
assert not (oh.DllCharacteristics & 0x8000), 'TSAWARE must be disabled'
assert oh.CheckSum == pe.generate_checksum() != 0
sec = oh.DATA_DIRECTORY[4]
assert sec.VirtualAddress > 0 and sec.Size > 0, 'missing Authenticode signature directory'

if pe_dir is not None:
    nt = pefile.PE(str(pe_dir / 'ntoskrnl.exe'))
    nt_exp = {s.name for s in nt.DIRECTORY_ENTRY_EXPORT.symbols}
    total_imports = 0
    for dll in pe.DIRECTORY_ENTRY_IMPORT:
        syms = [i.name for i in dll.imports]
        total_imports += len(syms)
        miss = [s.decode() for s in syms if s not in nt_exp]
        assert not miss, f'missing imports from {dll.dll.decode()}: {miss}'
    assert total_imports == 23, total_imports

# Cert, osslsigncode, and PKCS#7 CTL member checks.
pem = subprocess.check_output(['openssl', 'x509', '-inform', 'DER', '-in', str(pkg / 'K60Test.cer')])
assert pem == pem_path.read_bytes()
for args in (['-in', str(image)], ['-in', str(cat)], ['-catalog', str(cat), '-in', str(image)]):
    subprocess.run(['osslsigncode', 'verify', '-CAfile', str(pem_path), *args], check=True, stdout=subprocess.DEVNULL)

signed = cms.ContentInfo.load(cat.read_bytes(), strict=True)['content']
assert len(signed['certificates']) == 1 and signed['certificates'][0].dump() == cert
ctl = signed['encap_content_info']['content'].parsed
assert ctl[0][0].native == '1.3.6.1.4.1.311.12.1.1'
assert ctl[3][0].native == '1.3.6.1.4.1.311.12.1.3'
members = {}
for entry in core.SequenceOf.load(ctl[4].dump(), spec=core.Sequence):
    attrs = {}
    digest = kind = None
    for pair in core.SetOf.load(entry[1].dump(), spec=core.Sequence):
        oid = pair[0].native
        if oid == '1.3.6.1.4.1.311.12.2.3':
            kind = pair[1].contents
            continue
        value = core.SetOf.load(pair[1].dump(), spec=core.Sequence)[0]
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
assert members == {
    'k60panel.inf': sha256(inf_bytes).digest(),
    'k60panel.sys': authenticode(image.read_bytes()),
}
print(f'PASS K60Panel package audit: TSAWARE=False checksum={oh.CheckSum:#x}, signed SYS+CAT+CTL(2), 0 INF conflicts, {23 if pe_dir else "skip"} PE imports')
