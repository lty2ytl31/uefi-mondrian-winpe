#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
work=$(realpath "${1:?usage: bash tests/test.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
cd "$here"
kit=10.0.28000.0
wdk="$work/tools/wdk/c/Include/$kit"
sdk="$work/tools/sdk/c/Include/$kit"
out="$work/checks"
mkdir -p "$out"
(cd "$work/firmware"; sha256sum -c "$here/../kmd/firmware.sha256")
bash ../kmd/build.sh "$work"
clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
    -fms-extensions -fms-compatibility -fms-compatibility-version=19.38 \
    -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
    -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
    -isystem "$wdk/km" -isystem "$wdk/shared" -isystem "$sdk/shared" \
    -isystem "$wdk/km/crt" -c fixture.c -o "$out/fixture.obj"
lld-link /dll /noentry /nodefaultlib /machine:arm64 /out:"$out/fixture.dll" \
    /libpath:"$work/tools/wdk/c/Lib/$kit/km/ARM64" "$out/fixture.obj" \
    "$work/artifacts/kernel/k60-a730.lib" cng.lib ntoskrnl.lib
for arg in "${@:2}"; do
    if [[ "$arg" == --acpi ]]; then
        python3 acpi.py "$work" ${K60_DSDT:+"$K60_DSDT"}
    fi
done
python3 test.py "$work" "${@:2}"
