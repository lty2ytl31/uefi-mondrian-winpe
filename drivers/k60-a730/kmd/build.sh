#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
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
power=power.c
sources=()
flags=()
if [[ ${A730_PANEL_BUILD:-0} == 1 ]]; then flags+=(-ffunction-sections -mno-implicit-float -fstack-protector-strong); fi
vendor="$work/dist/sm8475"
target="$lib/k60-a730.lib"
if [[ ${2:-} == --first ]]; then
    flags+=(-DA730_DISPLAY_QUEUE)
    python3 first/inputs.py "$vendor" "$out"
    power=first/power_table.c
    sources+=(first/rails.c first/engine.c first/cp.c "$out/PongAdrenoClocks.c" "$out/PongAdrenoZap.c")
    sources+=(first/windows.c first/display.c first/register.c first/smmu.c first/synced.c "$out"/ArmSmmu4K{,Context,Program,Audit,Streams}.c)
    target="$lib/k60-first-submit.lib"
elif [[ $# != 1 ]]; then
    echo "usage: bash kmd/build.sh WORK [--first]" >&2
    exit 2
fi
sources=(firmware.c transport.c gmu.c hfi.c "$power" handshake.c wddm.c desktop.c binary.c "${sources[@]}")
objects=()
for src in "${sources[@]}"; do
    f=$(basename "$src" .c)
    clang "${flags[@]}" --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
        -fms-extensions -fms-compatibility -fms-compatibility-version=19.38 \
        -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
        -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
        -I"$out" -isystem "$wdk/km" -isystem "$wdk/shared" -isystem "$sdk/shared" \
        -isystem "$wdk/km/crt" -I"$vendor" -c "$src" -o "$out/$f.obj"
    objects+=("$out/$f.obj")
done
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
llvm-ar rcsD "$target.new" "${objects[@]}"
mv "$target.new" "$target"
