#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
work=$(realpath "${1:?usage: bash portable/build.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
build="$work/portable/build"
mkdir -p "$build"
export PATH="$work/tools/mingw/bin:$PATH"
python3 "$here/legacy.py" "$work"
python3 "$here/pack.py" "$work" "$build"
cd "$build"
cp "$here"/{main.rc,ui.h} .
sed 's/version="0\.1\.0\.0"/version="0.2.0.0"/' "$here/app.manifest" > app.manifest
aarch64-w64-mingw32-windres -c 65001 -I . main.rc -O coff -o app.res.o
aarch64-w64-mingw32-clang -std=c11 -O2 -Wall -Wextra -Werror -municode -mwindows \
    -D_WIN32_WINNT=0x0a00 -I. -I"$work/src/zlib" "$here/app.c" app.res.o \
    "$work/build/z/libz.a" -lbcrypt -lgdi32 -luser32 -static \
    -Wl,--no-insert-timestamp,-Map,app.map -o K60-Adreno730-ARM64.exe
python3 "$here/verify.py" "$work" "$build/K60-Adreno730-ARM64.exe"
python3 "$here/../tests/imports.py" "$work" --graphics --portable "$build/K60-Adreno730-ARM64.exe" --compat
for arch in arm64 x86; do
    python3 "$here/../tests/imports.py" "$work" --d7vk "$arch"
done
cp K60-Adreno730-ARM64.exe "$work/K60-Adreno730-ARM64.exe.new"
mv "$work/K60-Adreno730-ARM64.exe.new" "$work/K60-Adreno730-ARM64.exe"
(cd "$work" && sha256sum K60-Adreno730-ARM64.exe | tee portable/exe.sha256)
