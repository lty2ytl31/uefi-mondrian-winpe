#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build a native Vulkan loader and separate per-application legacy Direct3D DLLs.
set -euo pipefail
work=$(realpath "${1:?usage: bash runtime.sh WORK loader|loader-x86|compat|d7vk}")
here=$(cd "$(dirname "$0")" && pwd)
export PATH="$work/tools/mingw/bin:$PATH"
root="$work/build/runtime"
out="$work/artifacts"
target=aarch64
processor=arm64
case "$2" in
  d7vk)
    python3 "$here/d7vk.py" "$work"
    bash "$here/runtime.sh" "$work" loader-arm64
    exec bash "$here/runtime.sh" "$work" loader-x86"
    ;;
  loader-arm64)
    root="$work/build/runtime-arm64"
    out="$out/d7vk/arm64"
    ;;
  loader-x86)
    root="$work/build/runtime-x86"
    out="$out/d7vk/x86"
    target=i686
    processor=x86
    ;;
  compat) mkdir -p "$out/compat" ;;
  loader) ;;
  *) exit 2 ;;
esac
mkdir -p "$out" "$root" "$work/dist"
cd "$root"
python3 - "$here" "$work" "${2:?loader or compat}" <<'PY'
import hashlib,sys,tarfile,urllib.request
from pathlib import Path
here,work = map(Path,sys.argv[1:3])
loader = sys.argv[3].startswith('loader')
for line in ((here/'d3d.lock').read_text()+(here/'runtime.lock').read_text()).splitlines():
    name,sha,repo,rev = line.split()
    if loader and not name.startswith('vk'): continue
    if not loader and not name.startswith('dxvk'): continue
    arc = work/'dist'/(name.replace('/','_')+'.tar.gz')
    if not arc.exists():
        with urllib.request.urlopen(f'https://codeload.github.com/{repo}/tar.gz/{rev}',timeout=120) as f:
            data = f.read()
        if hashlib.sha256(data).hexdigest() != sha: raise ValueError(arc)
        arc.write_bytes(data)
    if hashlib.sha256(arc.read_bytes()).hexdigest() != sha: raise ValueError(arc)
    out = Path(name)
    if (out/'.pin').exists():
        if (out/'.pin').read_text() != sha: raise RuntimeError('use a fresh runtime build')
        continue
    out.mkdir(parents=True,exist_ok=True)
    with tarfile.open(arc) as tf:
        for f in tf:
            _,_,f.name = f.name.partition('/')
            if f.name: tf.extract(f,out,filter='data')
    (out/'.pin').write_text(sha)
PY
case "$2" in
  loader|loader-arm64|loader-x86)
    cross=(-G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR="$processor"
           -DCMAKE_C_COMPILER="$target-w64-mingw32-clang" -DCMAKE_CXX_COMPILER="$target-w64-mingw32-clang++"
           -DCMAKE_ASM_COMPILER="$target-w64-mingw32-clang" -DCMAKE_RC_COMPILER="$target-w64-mingw32-windres"
           -DCMAKE_BUILD_TYPE=Release)
    if [[ "$2" != loader ]]; then cross+=(-DCMAKE_SHARED_LINKER_FLAGS=-Wl,--no-insert-timestamp); fi
    cmake -S vkheaders -B headers "${cross[@]}" -DCMAKE_INSTALL_PREFIX="$root/kit" \
        -DVULKAN_HEADERS_ENABLE_TESTS=OFF -DVULKAN_HEADERS_ENABLE_MODULE=OFF
    cmake --install headers
    cmake -S vkloader -B loader "${cross[@]}" -DUSE_GAS=ON -DBUILD_TESTS=OFF \
        -DCMAKE_PREFIX_PATH="$root/kit" -DVulkanHeaders_DIR="$root/kit/share/cmake/VulkanHeaders"
    cmake --build loader --target vulkan -j "${JOBS:-3}"
    cp "$(find loader -type f -name vulkan-1.dll -print -quit)" "$out/"
    ;;
  compat)
    cat > cross.ini <<'EOF'
[binaries]
c = 'aarch64-w64-mingw32-clang'
cpp = 'aarch64-w64-mingw32-clang++'
ar = 'llvm-ar'
strip = 'llvm-strip'
windres = 'aarch64-w64-mingw32-windres'
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'windows'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
[built-in options]
cpp_link_args = ['-static']
EOF
    opts=()
    if test -e compat/build.ninja; then opts+=(--reconfigure); fi
    meson setup "${opts[@]}" compat dxvk --cross-file "$root/cross.ini" --wrap-mode=nodownload \
        -Dbuildtype=release -Doptimization=2 -Denable_d3d10=true -Denable_d3d11=true \
        -Denable_dxgi=true -Denable_d3d8=true -Denable_d3d9=true
    ninja -C compat -j "${JOBS:-3}"
    cp compat/src/{d3d8,d3d9,d3d10,d3d11,dxgi}/*.dll "$out/compat/"
    ;;
  *) exit 2 ;;
esac
