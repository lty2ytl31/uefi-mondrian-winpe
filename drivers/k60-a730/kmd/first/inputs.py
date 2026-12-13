#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pin the SM8475 clock sequencer and register profile independently of HEAD."""
from hashlib import sha256
from pathlib import Path
import sys
from urllib.request import urlopen

rev = '76552b88441757defce4080a241c2f0ea7464538'
url = f'https://raw.githubusercontent.com/mzyxsl/UniXNU-mondrian/{rev}/drivers/PongAdreno/'
pins = {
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
            # The MS ABI gives a plain enum a signed int type. Comparing
            # 0x8b91a000 with uint64_t would sign-extend the board address.
            enum = b'PongZapReservedPhysical=0x8b91a000,'
            if data.count(enum) != 1:
                sys.exit('unexpected PAS header')
            data = data.replace(enum, b'')
            data = data.replace(b'#include <stdint.h>', b'#include <stdint.h>\n'
                b'/* ARM64 Windows: use a physical address, not a signed enum. */\n'
                b'#define PongZapReservedPhysical UINT64_C(0x8b91a000)')
        (out / name).write_bytes(data)
