#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
work=$(realpath "${1:?usage: bash install/build.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
j="$work/pe-install"
bin="$j/build"
app=K60-Adreno730-PE-Setup-ARM64.exe
if [[ ${2:-} != --repack ]]; then
    bash "$here/kmd.sh" "$work"
    bash "$here/sign.sh" "$work"
fi
(cd "$j/package"; sha256sum -c "$j/checks/driver.sha256")
python3 -B "$here/check_package.py" "$work"
export PATH="$work/tools/mingw/bin:$PATH"
python3 -B - "$here" "$bin" <<'PY'
from pathlib import Path
import sys
here, build = map(Path,sys.argv[1:])
sys.path.insert(0,str(here.parent/'portable'))
from pack import emit
names = ['K60A730.inf','K60A730.cat','K60A730.sys','K60Board.sys','K60Test.cer']
emit({n:(build.parent/'package'/n).read_bytes() for n in names},build)
PY
cd "$bin"
cp "$here"/{main.rc,ui.h} .
sed 's/730.Portable/730.PESetup/;s/0.1.0.0/0.4.0.1/' "$here/../portable/app.manifest" > app.manifest
aarch64-w64-mingw32-windres -c 65001 -I . main.rc -O coff -o app.res.o
aarch64-w64-mingw32-clang -std=c11 -O2 -Wall -Wextra -Werror -municode -mwindows \
    -D_WIN32_WINNT=0x0a00 -I. -I"$work/src/zlib" "$here/setup.c" app.res.o \
    "$work/build/z/libz.a" -lbcrypt -luser32 -lcfgmgr32 -ladvapi32 -static \
    -Wl,--no-insert-timestamp,-Map,setup.map -o "$app"
python3 "$here/../tests/imports.py" "$work" --installer "$bin/$app"
cp "$app" "$work/$app.new"
mv "$work/$app.new" "$work/$app"
(cd "$work"; sha256sum "$app" | tee "$j/checks/setup.sha256")
