#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
out=$(realpath "${1:?output}")
cd "$(dirname "$0")"
A730_PANEL_BUILD=1 bash build.sh "$out" --first
v=10.0.28000.0
w=$out/tools/wdk/c
mkdir -p "$out/obj"
for n in dod desktop; do
    clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -mno-implicit-float -fstack-protector-strong -ffunction-sections -ffreestanding -fno-builtin \
        -fms-extensions -fms-compatibility -fms-compatibility-version=19.38 \
        -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
        -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
        -isystem "$w/Include/$v/km" -isystem "$w/Include/$v/shared" \
        -isystem "$out/tools/sdk/c/Include/$v/shared" -isystem "$w/Include/$v/km/crt" \
        -I"$out/build/kmd" -c "$n.c" -o "$out/obj/$n.obj"
done
lld-link /driver /subsystem:native,10.0 /release /tsaware:no /opt:ref /opt:icf /include:A730SetVidPnSourceAddress /machine:arm64 /nodefaultlib /entry:GsDriverEntry /map:"$out/obj/dod.map" \
    /export:A730PanelAttach /export:A730PanelDetach /Brepro /dynamicbase /nxcompat /out:"$out/K60Panel.sys" /libpath:"$w/Lib/$v/km/ARM64" \
    "$out/obj/dod.obj" "$out/obj/desktop.obj" "$out/artifacts/kernel/k60-first-submit.lib" displib.lib cng.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib
