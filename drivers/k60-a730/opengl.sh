#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build a WGL ICD, restricted to the sibling Turnip Vulkan module.
set -euo pipefail
work=$(realpath "${1:?usage: bash opengl.sh WORK}")
here=$(cd "$(dirname "$0")" && pwd)
export PATH="$work/tools/mingw/bin:$PATH"
test -s "$work/build/z/libz.a" || bash "$here/turnip.sh" "$work"
cd "$work/src/mesa"
python3 - <<'PY'
from pathlib import Path
screen = Path("src/gallium/drivers/zink/zink_screen.c")
s = screen.read_text()
if "K60_WGL_LOCAL_ONLY" not in s:
    a = s.index("   if (!mod) mod = LoadLibraryExA(icd_name")
    b = s.index("   if (!mod) return TRUE;",a)
    s = s[:a] + "   /* K60_WGL_LOCAL_ONLY */\n" + s[b:]
    s = s.replace("LoadLibraryExA(full, NULL, LOAD_WITH_ALTERED_SEARCH_PATH)",
                  "LoadLibraryExA(full, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32)")
    a = s.index("   } else\n#endif\n   {\n      screen->loader_lib = util_dl_open(VK_LIBNAME);")
    b = s.index("   if (!screen->vk_GetInstanceProcAddr",a)
    s = s[:a] + "   } else {\n      goto fail;\n   }\n#else\n" + s[s.index("   {\n",a):b] + "#endif\n" + s[b:]
    screen.write_text(s)
rc = Path("src/gallium/targets/wgl/adreno740_ogl.rc")
rc.write_text(rc.read_text().replace("Adreno 740 OpenGL 4.6 Zink ICD (Mesa 27.0)",
              "K60 experimental Mesa Zink ICD").replace("adreno740_ogl.dll","k60_zink.dll"))
PY
out="$work/build/zink"
meson setup "$out" --cross-file "$work/build/arm64.ini" --wrap-mode=nodownload \
    -Dbuildtype=release -Doptimization=2 -Dplatforms=windows \
    -Dgallium-drivers=zink -Dvulkan-drivers= -Dgallium-wgl-dll-name=k60_zink \
    -Dopengl=true -Dgles1=disabled -Dgles2=disabled -Degl=disabled \
    -Dglx=disabled -Dllvm=disabled -Dspirv-tools=disabled \
    -Dmicrosoft-clc=disabled -Dvideo-codecs= -Dzstd=disabled \
    -Dzlib=disabled -Dexpat=disabled -Dxmlconfig=disabled \
    -Dbuild-tests=false -Dshader-cache=enabled
ninja -C "$out" -j "${JOBS:-6}" src/gallium/targets/wgl/k60_zink.dll
cp "$out/src/gallium/targets/wgl/k60_zink.dll" "$work/artifacts/"
