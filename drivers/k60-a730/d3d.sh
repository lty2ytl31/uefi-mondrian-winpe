#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
work=$(realpath "${1:?usage: bash d3d.sh WORK prepare|11|12}")
here=$(cd "$(dirname "$0")" && pwd)
export PATH="$work/tools/mingw/bin:$PATH"
root="$work/build/direct3d"
out="$work/artifacts"
mkdir -p "$out"
if [[ ${2:-} == prepare ]]; then
    python3 "$here/d3d.py" "$work"
    exit
fi
test -s "$root/.prepared" || { echo 'run prepare first' >&2; exit 1; }
cd "$root"
case "${2:-}" in
  11)
    make -C umd/11 -j"${JOBS:-4}" PREFIX=aarch64-w64-mingw32 \
        UMD_NAME=k60_d3d11umd DEF_FILE=adreno740_d3d11umd.def \
        DXVK_PATH="$root/dxvk" WDK_INC="$root/kit" BUILD_DIR="$root/build11"
    cp build11/dist/k60_d3d11umd.dll "$out/"
    ;;
  12)
    cat > arm64.ini <<'EOF'
[binaries]
c = 'aarch64-w64-mingw32-clang'
cpp = 'aarch64-w64-mingw32-clang++'
ar = 'llvm-ar'
strip = 'llvm-strip'
windres = 'aarch64-w64-mingw32-windres'
widl = 'aarch64-w64-mingw32-widl'
widl-mingw-tools-fallback = 'aarch64-w64-mingw32-widl'
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'windows'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF
    meson setup build12 vkd --cross-file "$root/arm64.ini" --wrap-mode=nodownload \
        -Dbuildtype=release -Doptimization=2 -Db_ndebug=true -Denable_tests=false \
        -Denable_extras=false -Denable_trace=false -Denable_umd=true
    ninja -C build12 -j"${JOBS:-4}"
    cxx=aarch64-w64-mingw32-clang++
    "$cxx" -O2 -DNDEBUG -std=c++14 -fno-exceptions -fno-rtti -Wno-ignored-attributes \
        -Iumd/12 -Ikmd -Ikmd/src -idirafter kit/um -idirafter kit/shared -idirafter kit/km \
        -c umd/12/adreno740_d3d12umd.cpp -o build12/umd.obj
    mapfile -t libs < <(find build12 -name '*.a' | sort)
    "$cxx" -shared -O2 -fno-exceptions -fno-rtti -Wl,--start-group build12/umd.obj \
        "${libs[@]}" -Wl,--end-group umd/12/adreno740_d3d12umd.def -static \
        -lwinpthread -lkernel32 -luser32 -lgdi32 -lversion -lpathcch -ladvapi32 \
        -lpsapi -lntdll -o "$out/k60_d3d12umd.dll"
    ;;
  *) exit 2 ;;
esac
