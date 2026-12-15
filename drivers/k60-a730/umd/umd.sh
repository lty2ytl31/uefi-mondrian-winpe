#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
o=$(realpath "${1:?output}")
cd "$(dirname "$0")"
v=10.0.28000.0
w=$o/tools/wdk/c/Include/$v
s=$o/tools/sdk/c/Include/$v
mkdir -p "$o/obj"
"$o/tools/mingw/bin/aarch64-w64-mingw32-clang" -DD3D_UMD_INTERFACE_VERSION=0x5002 -std=c11 -O2 -ffreestanding -fms-extensions \
  -Wall -Wextra -Werror -Wno-pragma-pack -Wno-unknown-pragmas -Wno-ignored-attributes \
  -isystem "$w/um" -isystem "$w/shared" -idirafter "$s/um" -idirafter "$s/shared" \
  -c umd_arm64.c -o "$o/obj/umd.obj"
lld-link /dll /noentry /machine:arm64 /release /Brepro /nodefaultlib /dynamicbase /nxcompat \
  /out:"$o/K60UmdArm64.dll" "$o/obj/umd.obj"
