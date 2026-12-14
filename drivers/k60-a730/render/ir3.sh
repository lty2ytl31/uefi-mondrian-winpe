#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Use a separate, pristine native Mesa build with -Dtools=drm-shim.
# The compiled test records a command buffer and has no QueueSubmit call.
set -euo pipefail
umask 077
[[ $# == 2 ]] || { echo 'usage: bash render/ir3.sh WORK MESA_NATIVE_BUILD' >&2; exit 2; }
work=$(realpath "$1")
build=$(realpath "$2")
src=$(cd "$(dirname "$0")" && pwd)
gen="$work/build/ir3"
out="$work/checks"
vk="$build/src/freedreno/vulkan"
shim="$build/src/freedreno/drm-shim/libfreedreno_noop_drm_shim.so"
test -s "$shim"
test -s "$vk/libvulkan_freedreno.so"
mkdir -p "$gen" "$out"
python3 - "$vk" "$gen/icd.json" <<'PY'
import json,sys
from pathlib import Path
vk=Path(sys.argv[1])
manifest=json.loads((vk/'freedreno_icd.x86_64.json').read_text())
manifest['ICD']['library_path']=str(vk/'libvulkan_freedreno.so')
Path(sys.argv[2]).write_text(json.dumps(manifest))
PY
for stage in vert frag; do
    glslangValidator -V --target-env vulkan1.0 -o "$gen/$stage.spv" "$src/scene.$stage"
    spirv-val --target-env vulkan1.0 "$gen/$stage.spv"
done
python3 - "$gen" <<'PY'
import re,sys,struct
from pathlib import Path
p=Path(sys.argv[1])
for suffix,name in [('vert','vertex'),('frag','fragment')]:
    raw=(p/(suffix+'.spv')).read_bytes()
    prev=p.parent/'vkframe'/(name+'.h')
    if prev.exists():
        reference=b''.join(struct.pack('<I',int(w,16))
                           for w in re.findall(r'0x[0-9a-fA-F]+',prev.read_text()))
        if raw!=reference: raise ValueError(f'{name} differs from Windows SPIR-V')
        print(name,'matches the Vulkan application SPIR-V')
    words=struct.iter_unpack('<I',raw)
    (p/(name+'.h')).write_text('static const uint32_t '+name+'[]={'+
                               ','.join(hex(w) for w, in words)+'};\n')
PY
read -r -a extra <<<"${HOST_CFLAGS:-}"
"${HOST_CC:-cc}" "${extra[@]}" -O2 -std=c11 -DK60_CAPTURE_IR3 -Wall -Wextra -Werror \
    -I"$gen" -I"$work/src/mesa/include" "$src/vulkan.c" -ldl -o "$gen/capture"
run_capture() {
    env VK_DRIVER_FILES="$gen/icd.json" VK_ICD_FILENAMES="$gen/icd.json" \
        MESA_SHADER_CACHE_DISABLE=true MESA_LOADER_DRIVER_OVERRIDE=msm \
        LD_PRELOAD="$shim" FD_CHIP_ID="$1" "$gen/capture"
}
run_capture 07030002 > "$gen/capture.txt" || { cat "$gen/capture.txt" >&2; exit 1; }
grep -E '^Device |^IR3 stage=|^Recorded ' "$gen/capture.txt"
code=0
run_capture 43050a01 > "$gen/foreign.txt" 2>&1 || code=$?
[[ $code == 3 ]] && grep -q 'Required A730v3 Turnip device unavailable' "$gen/foreign.txt" ||
    { cat "$gen/foreign.txt" >&2; exit 1; }
cp "$gen/capture.txt" "$out/turnip-ir3.txt"
echo 'The A740 control exited before device creation.'
