#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
work=$(realpath "${1:?usage: bash tests/first.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
cd "$here"
kit=10.0.28000.0
wdk="$work/tools/wdk/c/Include/$kit"
sdk="$work/tools/sdk/c/Include/$kit"
out="$work/checks"
mkdir -p "$out"
(cd "$work/firmware"; sha256sum -c "$here/../kmd/firmware.sha256")
bash ../kmd/build.sh "$work" --first
clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
    -fms-extensions -fms-compatibility -fms-compatibility-version=19.38 \
    -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
    -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
    -isystem "$wdk/km" -isystem "$wdk/shared" -isystem "$sdk/shared" \
    -isystem "$wdk/km/crt" -I"$work/build/kmd" -c first.c -o "$out/first.obj"
lld-link /dll /noentry /nodefaultlib /machine:arm64 /out:"$out/first.dll" \
    /libpath:"$work/tools/wdk/c/Lib/$kit/km/ARM64" "$out/first.obj" \
    "$work/artifacts/kernel/k60-first-submit.lib" cng.lib ntoskrnl.lib hal.lib
python3 acpi.py "$work" ${K60_DSDT:+"$K60_DSDT"}
python3 first.py "$work"
