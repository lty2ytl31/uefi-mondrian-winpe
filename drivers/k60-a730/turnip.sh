#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
work=$(realpath "${1:?usage: bash turnip.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
export PATH="$work/tools/mingw/bin:$PATH"
python3 "$here/port.py" "$work"
mkdir -p "$work/build/z" "$work/artifacts"
(
    cd "$work/build/z"
    aarch64-w64-mingw32-clang -O2 -c "$work/src/zlib"/{adler32,compress,crc32,deflate,gzclose,gzlib,gzread,gzwrite,infback,inffast,inflate,inftrees,trees,uncompr,zutil}.c
    llvm-ar rcs libz.a ./*.o
)
cd "$work/src/mesa"
out="$work/build/turnip"
meson setup "$out" --cross-file "$work/build/arm64.ini" --wrap-mode=nodownload \
    -Dbuildtype=release -Doptimization=2 -Dplatforms=windows \
    -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm \
    -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled \
    -Dglx=disabled -Dllvm=disabled -Dspirv-tools=disabled \
    -Dmicrosoft-clc=disabled -Dvideo-codecs= -Dzstd=disabled \
    -Dzlib=disabled -Dexpat=disabled -Dxmlconfig=disabled \
    -Dbuild-tests=false -Dshader-cache=enabled
ninja -C "$out" -j "${JOBS:-6}" src/freedreno/vulkan/{vulkan_freedreno.dll,freedreno_icd.aarch64.json}
cp "$out"/src/freedreno/vulkan/vulkan_freedreno.dll "$work/artifacts/"
python3 - "$out" "$work/artifacts" <<'PY'
import sys, json
from pathlib import Path
j = json.loads((Path(sys.argv[1])/"src/freedreno/vulkan/freedreno_icd.aarch64.json").read_text())
j["ICD"]["library_path"] = r".\vulkan_freedreno.dll"
(Path(sys.argv[2])/"k60_turnip.json").write_text(json.dumps(j, indent=2)+"\n")
PY
