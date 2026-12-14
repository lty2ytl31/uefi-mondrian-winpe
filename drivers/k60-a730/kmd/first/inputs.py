#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Pin the SM8475 clock sequencer and register profile independently of HEAD."""
from hashlib import sha256
from pathlib import Path
import sys
from urllib.request import urlopen

rev = '76552b88441757defce4080a241c2f0ea7464538'
url = f'https://raw.githubusercontent.com/mzyxsl/UniXNU-mondrian/{rev}/drivers/PongAdreno/'
pins = {
    'ArmSmmu4K/ArmSmmu4K.c': '0adb19b483e56e723014ed6cfe2c29f9d9735ae2770f62cf0057b22937dbd157',
    'ArmSmmu4K/ArmSmmu4K.h': 'e25063b9134afc7eb79e7c030bc2858608cf0ade5da714d5dfd600fee5007e8e',
    'ArmSmmu4K/ArmSmmu4KContext.c': '1c85579365c0c60eb06e4ae15324661e16cfd5d6cae97bfc557faf181f4f8bc8',
    'ArmSmmu4K/ArmSmmu4KContext.h': '6d2a1a7a0ce88997849a4a339ea2a0465442abe2523b941784f9707b94464c6f',
    'ArmSmmu4K/ArmSmmu4KProgram.c': '3b1d4911b0a48f90b09c721ffd2eb95dbfc02e96165009b23f8c98841f36e2b0',
    'ArmSmmu4K/ArmSmmu4KProgram.h': 'f7985f9dd0b6d338fbe22bf98d3905a6b48dde4c309aa35382045192dfee58f6',
    'ArmSmmu4K/ArmSmmu4KAudit.c': '594739cebc43926b1cb0a0e965867bcf1edfb90fab9c51465b65fa47be3755c1',
    'ArmSmmu4K/ArmSmmu4KAudit.h': '1f313acd46db3dfecc115b8c885c5c43f7d23f73690a6157f900dfc77b2c9f6a',
    'ArmSmmu4K/ArmSmmu4KStreams.c': '2ae46b4c20aa159bc260087ec07582f9f988cf3d9840a626c33bcd13874814e3',
    'ArmSmmu4K/ArmSmmu4KStreams.h': '1cfca0b4e3acba420cc829098b52d61c4905ec64d2aa57883dedae9dfb212969',
    'ArmSmmu4K/LICENSE': '7a730b868c1ff986cdfc210a7b140ab4e0a31bf7db1d15db901427973efaa70f',
    'PongAdrenoZap.c': '77a944203ab44638850b1462b226a4a44b2526beef39e36b9d15760f1efb1951',
    'PongAdrenoZap.h': 'a2f90b6e621ab62e1f5a38bf4176e9d7965ddae858fc4e4dde2bf149a1f22b73',
    'PongAdrenoCpProfile.h': 'e047e4da8f172c188c9d4f45104b70db5ac106df2f56c9e73c5830904dbf5d17',
    'PongAdrenoClocks.c': 'fe2d090bfefbfde8d6eb0e3d8211736424284b1450dc9037e09f16f70e402608',
    'PongAdrenoClocks.h': '17db4afca1f3a153788f7805237865280da07d35ed4951b37c3051adaef85689',
}
if __name__ == '__main__':
    dest = Path(sys.argv[1])
    out = Path(sys.argv[2])
    dest.mkdir(parents=True, exist_ok=True)
    for name, expected in pins.items():
        target = dest / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if target.is_file():
            data = target.read_bytes()
        else:
            with urlopen(url + name, timeout=30) as response:
                data = response.read(128*1024)
        if sha256(data).hexdigest() != expected:
            sys.exit(f'Unexpected content for {name}')
        if not target.is_file():
            target.write_bytes(data)
        if name == 'PongAdrenoZap.h':
            # Board v2 owns the verified relocatable PAS13 carve-out.
            import re
            data, n = re.subn(rb'PongZapReservedPhysical=0x[0-9a-f]+,', b'', data)
            if n != 1:
                raise ValueError('ZAP header drift')
        if name == 'PongAdrenoZap.c':
            check = b'reserved->physical!=PongZapReservedPhysical'
            if data.count(check) != 1:
                raise ValueError('ZAP implementation drift')
            data = data.replace(check, b'!reserved->physical || (reserved->physical&4095u) || '
                b'reserved->physical>(UINT64_C(1)<<36)-PongZapReservedBytes || '
                b'(ops->smccc_width==32 && reserved->physical>UINT64_C(0x100000000)-PongZapReservedBytes)')
        (out / target.name).write_bytes(data)
