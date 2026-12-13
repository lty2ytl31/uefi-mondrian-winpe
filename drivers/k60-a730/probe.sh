#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
work=$(realpath "${1:?usage: bash probe.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
export PATH="$work/tools/mingw/bin:$PATH"
mkdir -p "$work/artifacts"
aarch64-w64-mingw32-clang -std=c11 -O2 -Wall -Wextra -Werror -municode -mwindows \
    -D_WIN32_WINNT=0x0a00 -I"$work/src/mesa/include" "$here/probe.c" \
    -ldxgi -ldxguid -ld3d9 -ld3d11 -ld3d12 -lopengl32 -lgdi32 -lcfgmgr32 -luser32 \
    -static -Wl,--no-insert-timestamp \
    -o "$work/artifacts/k60-check.exe"
