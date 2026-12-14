#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build a real offscreen graphics workload. The host test selects CPU Vulkan only.
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1
[[ $# == 2 ]] || { echo 'usage: bash render/verify.sh WORK TURNIP_DLL' >&2; exit 2; }
work=$(realpath "$1")
icd=$(realpath "$2")
src=$(cd "$(dirname "$0")" && pwd)
gen="$work/build/vkframe"
dst="$work/artifacts"
report="$work/checks"
tests="$src/../tests"
frame="$work/pe-install/checks/initialized"
mkdir -p "$gen" "$dst" "$report"
test -f "$frame.frame"
test -f "$frame.pm4"
export PATH="$work/tools/mingw/bin:$PATH"
rc=0
python3 "$tests/turnip.py" "$icd" "$frame.pm4" || rc=$?
if ((rc!=0)); then
    if ((rc!=77)) || [[ ${STRICT_PM4:-0} == 1 ]]; then exit "$rc"; fi
    echo 'Private emitter comparison unavailable. Continuing public Vulkan tests.' >&2
fi
glslangValidator -V --target-env vulkan1.0 --vn vertex -o "$gen/vertex.h" "$src/scene.vert"
glslangValidator -V --target-env vulkan1.0 --vn fragment -o "$gen/fragment.h" "$src/scene.frag"
args=(-O2 -std=c11 -Wall -Wextra -Werror -I"$gen" -I"$work/src/mesa/include" "$src/vulkan.c")
aarch64-w64-mingw32-clang "${args[@]}" -static -Wl,--no-insert-timestamp -o "$dst/K60-Vulkan-ARM64.exe"
if [[ ! "$dst/vulkan_freedreno.dll" -ef "$icd" ]]; then
    cp "$icd" "$dst/vulkan_freedreno.dll"
fi
aarch64-w64-mingw32-clang -O2 -std=c11 -Wall -Wextra -Werror -municode -static \
    -Wl,--no-insert-timestamp "$src/ib_check.c" -lcfgmgr32 -o "$dst/K60-IB-ARM64.exe"
python3 "$tests/imports.py" "$work" --installer "$dst/K60-IB-ARM64.exe"
python3 "$tests/imports.py" "$work" --offscreen
read -r -a extra <<<"${HOST_CFLAGS:-}"
"${HOST_CC:-cc}" "${extra[@]}" "${args[@]}" -ldl -o "$gen/reference"
export VK_DRIVER_FILES="${LVP_ICD:-/usr/share/vulkan/icd.d/lvp_icd.json}"
test -f "$VK_DRIVER_FILES"
export VK_ICD_FILENAMES="$VK_DRIVER_FILES"
export MESA_SHADER_CACHE_DISABLE=true
# No Windows executable or device operation is used in the host run.
tmp=$(mktemp -d "$gen/test.XXXXXXXX")
trap 'rm -f "$tmp/sample.rgba"; rmdir "$tmp"' EXIT
"$gen/reference" "$tmp/sample.rgba"
python3 "$tests/frame.py" "$frame.frame" "$tmp/sample.rgba" "$report/offscreen.png"
code=0
"$gen/reference" --require-a730 || code=$?
[[ $code == 3 ]] || { echo 'Hardware selector accepted a software device' >&2; exit 1; }
mv "$tmp/sample.rgba" "$report/lavapipe.rgba"
(cd "$dst"; sha256sum K60-IB-ARM64.exe K60-Vulkan-ARM64.exe vulkan_freedreno.dll) > "$report/offscreen.sha256"
