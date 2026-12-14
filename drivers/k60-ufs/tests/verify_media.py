#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify the staged, unbooted Windows volume, boot disk and driver store."""
from hashlib import sha1, sha256
from pathlib import Path
import argparse
import re
import subprocess
import sys
import tempfile

import hivex
import pefile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import layout as m


def verify(ntfs, fat, bcd, kit, tmp):
    m.regular(ntfs, m.COUNT*m.BS)
    m.regular(fat, m.FAT_BLOCKS*m.BS)
    m.regular(bcd)
    m.check(tmp.is_dir() and not tmp.is_symlink(), 'scratch directory')

    def contents(path):
        return subprocess.check_output(['ntfscat', ntfs, path])

    def names(path):
        return subprocess.check_output(['ntfsls', '-p', path, ntfs], text=True).splitlines()

    def key(h, path):
        node = h.root()
        for name in path.split('/'):
            node = h.node_get_child(node, name)
            m.check(node, (path, name))
        return node

    def value(h, path, name):
        v = h.node_get_value(key(h, path), name)
        m.check(v, (path, name))
        return h.value_value(v)[1]

    def dword(h, path, name, expected):
        m.check(value(h, path, name) == expected.to_bytes(4, 'little'), (path, name))

    def disk_file(name):
        return m.regular(kit / name).read_bytes()

    def store(stem):
        folders = [s for s in names(repo)
                   if re.fullmatch(stem + r'\.inf_arm64_[0-9a-f]{16}', s, re.I)]
        m.check(len(folders) == 1, (stem, folders))
        return repo + '/' + folders[0] + '/'

    root = {s.lower() for s in names('/')}
    m.check(not any(s.startswith(('k60-vm-', 'k60guest', 'k60-guest', 'k60-ufs-vm'))
                    or s in ('guest.cmd', 'service.cmd') for s in root), 'test files present')
    sys = '/Windows/System32/'
    repo = sys + 'DriverStore/FileRepository'
    directory = store('K60Ufs')
    for suffix in ['inf', 'cat', 'sys']:
        f = 'K60Ufs.' + suffix
        m.check(contents(directory+f) == disk_file(f), ('DriverStore', f))
    m.check(contents('/Windows/INF/oem1.inf') == disk_file('K60Ufs.inf'), 'oem1')
    image = disk_file('K60Ufs.sys')
    m.check(contents(sys+'drivers/K60Ufs.sys') == image, 'service copy')
    driver = pefile.PE(data=image)
    port = pefile.PE(data=contents(sys+'drivers/storport.sys'))
    m.check(driver.FILE_HEADER.Machine == port.FILE_HEADER.Machine == 0xaa64 and
            driver.OPTIONAL_HEADER.Subsystem == 1 and
            driver.OPTIONAL_HEADER.DATA_DIRECTORY[4].Size, 'signed ARM64 driver')
    exports = {item.name for item in port.DIRECTORY_ENTRY_EXPORT.symbols}
    imports = []
    for lib in driver.DIRECTORY_ENTRY_IMPORT:
        m.check(lib.dll.lower() == b'storport.sys', 'unexpected kernel import')
        for item in lib.imports:
            m.check(item.name and item.name in exports, item.name)
            imports.append(item.name)
    print(f'PASS installed package equals driver store, {len(imports)} Storport imports')
    boot = hivex.Hivex(str(bcd))
    elements = 'Objects/{7619dcc9-fafe-11d9-b411-000476eba25f}/Elements/'
    entries = [value(boot, elements+n, 'Element') for n in
               ('11000001', '21000001', '16000049', '26000022')]
    dev = entries[0]
    m.check(len(dev) == 88 and entries[1] == dev and dev[32:48] == m.guid(m.PART_ID)
            and dev[56:72] == m.guid(m.DISK_ID) and entries[2:] == [b'\1', b'\1'],
            'flat BCD targets or loader flags')
    with tempfile.TemporaryDirectory(dir=tmp) as d:
        folder = Path(d)
        subprocess.run(['mcopy', '-i', fat, '::/EFI/Microsoft/Boot/BCD',
                        folder/'BCD'], check=True)
        m.check((folder/'BCD').read_bytes() == bcd.read_bytes(), 'ESP BCD differs')
        subprocess.run(['mcopy', '-i', fat, '::/EFI/Boot/bootaa64.efi',
                        folder/'loader'], check=True)
        m.check(pefile.PE(str(folder/'loader')).FILE_HEADER.Machine == 0xaa64,
                'ARM64 EFI loader')
        print('PASS flat BCD partition GUIDs, WinPE, testsigning, ARM64 boot manager')
        for hive in ['SYSTEM', 'SOFTWARE']:
            (folder/hive).write_bytes(contents(sys+'config/'+hive))
        system = hivex.Hivex(str(folder/'SYSTEM'))
        software = hivex.Hivex(str(folder/'SOFTWARE'))
        dword(system, 'Select', 'Default', 1)
        services = 'ControlSet001/Services/'
        for service, start in [('K60Ufs', 0), ('storufs', 4), ('K60A730', 3)]:
            path = services+service
            dword(system, path, 'Start', start)
            m.check(not system.node_get_child(key(system, path), 'StartOverride'), service)
        path = services+'K60Ufs'
        dword(system, path, 'Type', 1)
        dword(system, path+'/Parameters', 'BusType', 19)
        for name in ('5', '0'):
            dword(system, path+'/Parameters/PnpInterface', name, 1)
        for hwid in ('ACPI/K60U0001', 'PCI/VEN_1B36&DEV_0013'):
            value(system, 'DriverDatabase/DeviceIds/'+hwid, 'oem1.inf')
        cert = disk_file('K60Test.cer')
        mark = sha1(cert).hexdigest().upper()
        for name in ('ROOT', 'TrustedPublisher'):
            path = 'Microsoft/SystemCertificates/'+name+'/Certificates/'+mark
            m.check(cert in value(software, path, 'Blob'), name)
        dword(software, 'Khronos/Vulkan/Drivers', r'X:\K60GPU\k60_turnip.json', 0)
        print('PASS ACPI/PCI boot bindings, K60Ufs=0, storufs=4, K60A730=3, trust stores')
    for f in (store('K60A730')+'K60A730.sys', '/K60GPU/k60_turnip.json',
              '/K60GPU/K60-Vulkan-ARM64.exe', '/K60Persist/K60State.exe',
              '/K60Persist/Prepare.cmd', '/K60Persist/Shutdown.cmd'):
        m.check(len(contents(f)) > 0, f)
    shell = contents(sys+'winpeshl.ini')
    m.check(b'K60Persist\\Prepare.cmd' in shell and b'WinPE Shell.exe' in shell and
            b'guest.cmd' not in shell and b'service.cmd' not in shell, 'desktop launcher')
    print('PASS desktop, persistence and GPU components preserved, no VM marker')
    print('K60Ufs.sys sha256', sha256(image).hexdigest())


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('ntfs', 'fat', 'bcd', 'kit', 'tmp'):
        ap.add_argument(name, type=Path)
    verify(**vars(ap.parse_args()))
