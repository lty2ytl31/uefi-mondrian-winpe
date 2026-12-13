#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
work=$(realpath "${1:?usage: bash kmd/build.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
out="$work/build/kmd"
lib="$work/artifacts/kernel"
ver=10.0.28000.0
wdk="$work/tools/wdk/c/Include/$ver"
sdk="$work/tools/sdk/c/Include/$ver"
mkdir -p "$out" "$lib"
cd "$here"
python3 - > "$out/digests.inc" <<'PY'
from pathlib import Path
pins = {name:bytes.fromhex(sha) for sha,name in
        (line.split() for line in Path('firmware.sha256').read_text().splitlines())}
print('static const unsigned char digests[IMAGE_COUNT][32] = {')
for f in ['a730_sqe.fw','gmu_gen70000.bin','a730_zap.mdt','a730_zap.b00','a730_zap.b01','a730_zap.b02']:
    if len(pins[f]) != 32: raise ValueError(f)
    print('{'+','.join(map(str,pins[f]))+'},')
print('};')
PY
for f in firmware transport gmu hfi power handshake wddm; do
    clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
        -fms-extensions -fms-compatibility -fms-compatibility-version=19.38 \
        -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
        -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
        -I"$out" -isystem "$wdk/km" -isystem "$wdk/shared" -isystem "$sdk/shared" \
        -isystem "$wdk/km/crt" -c "$f.c" -o "$out/$f.obj"
done
objects=("$out"/{wddm,transport,firmware,gmu,hfi,power,handshake}.obj)
# Clang's MSVC target puts wall-clock time in the unsigned COFF header.
# Only normalize our own objects, before building the static library.
python3 - "${objects[@]}" <<'PY'
import sys
from pathlib import Path
for member in sys.argv[1:]:
    with Path(member).open("r+b") as f:
        header = f.read(20)
        if len(header) != 20 or header[:2] != b'\x64\xaa' or header[16:18] != bytes(2):
            raise ValueError("expected a regular AArch64 COFF object")
        f.seek(4)
        f.write(bytes(4))
PY
llvm-ar rcsD "$lib/k60-a730.lib" "${objects[@]}"
