"""Compare packed boot images, ACPI installation checksums and iASL output."""
import runpy, struct, sys
from pathlib import Path
from hashlib import sha256

w = Path(sys.argv[1]).resolve()
control = w.parent / 'bus1-mbi-preflight'
verify = runpy.run_path(str(Path(__file__).with_name('verify-winpe-hw.py')))
frame = struct.pack('<BBHIQIHH', 13, 24, 0, 0, 0x17110000, 1, 16, 800)

def checksum(data):
    data = bytearray(data)
    struct.pack_into('<I', data, 4, len(data))
    data[9] = (data[9] - sum(data)) & 255
    return bytes(data)

def records(data):
    assert data[:4] == b'APIC' and len(data) == int.from_bytes(data[4:8], 'little')
    assert sum(data) % 256 == 0
    pos = 44
    rows = []
    while pos < len(data):
        size = data[pos+1]
        assert size >= 2 and pos+size <= len(data)
        rows.append(data[pos:pos+size])
        pos += size
    return rows

def extract(root, extra):
    image = root / 'K60-Win11-USB-Install-boot_b.img'
    fd, fv = verify['payload'](image)
    tables = verify['read_tables'](fv, True)
    assert b'IORT' not in tables
    data = checksum(tables[b'APIC'])
    assert data == (root/'acpi/APIC.aml').read_bytes()
    rows = records(data)
    assert [(r[0], len(r)) for r in rows] == [(11,80)]*8+[(12,24),(15,20)]+[(13,24)]*extra
    rt = (root/'acpi/roundtrip/APIC.aml').read_bytes()
    wide = records(rt)
    assert len(wide) == len(rows)
    for n in range(8):
        assert wide[n] == bytes([11,82])+rows[n][2:]+rows[n+1][:2]
    assert wide[8:] == rows[8:]
    assert rt == checksum(data[:44]+b''.join(wide))
    print('PASS', root.name, 'image', sha256(image.read_bytes()).hexdigest(),
          'MADT', len(data), 'iASL', len(rt), 'eight 80->82 GICC records only')
    return data, rt

a, b = w/'acpi', control/'acpi'
names = {p.name for p in a.glob('*.aml')}
assert names == {p.name for p in b.glob('*.aml')} and len(names) == 13 and 'IORT.aml' not in names
for n in names-{'APIC.aml'}:
    assert (a/n).read_bytes() == (b/n).read_bytes(), n
for n in ['MCFG.aml','WRC0.aml','PCI0.aml']:
    assert (a/n).read_bytes() == (a/'roundtrip'/n).read_bytes()
before, oldrt = extract(control, 0)
after, newrt = extract(w, 1)
def canonical(data):
    return data == checksum(before+frame)
assert canonical(after) and newrt == checksum(oldrt+frame)
print('PASS identical 12 other ACPI tables, no IORT, sole added frame',frame.hex())
bad = [checksum(after+frame), checksum(after[:-1]), after[:9]+bytes([after[9]^1])+after[10:]]
for i in range(len(frame)):
    data = bytearray(after)
    data[len(before)+i] ^= 1
    bad.append(checksum(data))
assert not any(map(canonical, bad))
print('PASS canonical MADT rejects', len(bad), 'mutations including duplicate, truncation and checksum')
