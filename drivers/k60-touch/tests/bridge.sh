#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
out=$(realpath "$1")
a=Build/mondrianTouchPkg/DEBUG_CLANGPDB/AARCH64/mondrian/WinPeAcpiTables/OUTPUT
python3 - "$a" "$out" <<'PY'
from pathlib import Path
import sys
a,out=map(Path,sys.argv[1:])
for name in ('WinPeTouch','WinPeGpuResources'):
    raw=(a/(name+'.aml')).read_bytes()
    if raw[:4]!=b'SSDT' or len(raw)!=int.from_bytes(raw[4:8],'little') or sum(raw)%256:
        raise ValueError(name)
    (out/(name+'.inc')).write_text(','.join(map(str,raw))+'\n')
PY
clang --target=aarch64-pc-windows-msvc -fshort-wchar -fno-builtin -ffreestanding \
    -mno-implicit-float -O2 -Wall -Werror -Wno-unused-function \
    -I Mu_Basecore/MdePkg/Include/AArch64 -I Mu_Basecore/MdePkg/Include \
    -I Silicon/Silicium/SiliciumPkg/Include -I "$out" \
    -c drivers/k60-touch/tests/loader.c -o "$out/touch.obj"
lld-link /subsystem:efi_application /entry:efi_main /nodefaultlib /machine:arm64 \
    "/out:$out/touch.efi" "$out/touch.obj"
