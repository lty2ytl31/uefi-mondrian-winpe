#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare a standalone ARM64 Turnip build. Never modify the system's driver store."""
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile

here = Path(__file__).resolve().parent
work = Path(sys.argv[1]).resolve()
tree = work / "src"
out = work / "build"
out.mkdir(exist_ok=True, parents=True)
mesa = tree / "mesa"
overlay = tree / "umd"

# Refuse other inputs. The transport overlay patches specific upstream code.
pins = {
    "mesa": "0f2ec0245930f6dfba3d5d182dd9ab8ccd7e2e36a9da008b511c37f171f2edce",
    "umd": "0fae2b45b5eae21250e396e2709d277a72c8bafc13415ed8e08973a687724bd0",
    "dx": "522a4307bd2c1f637fdd65f4a81180afb8ca72284e44d9f6dabc3de7c15d4bbe",
    "zlib": "17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c",
}
for name, sha in pins.items():
    archive = work / "dist" / (name + ".tar.gz")
    if hashlib.sha256(archive.read_bytes()).hexdigest() != sha:
        sys.exit(f"unexpected input: {archive}")
    dest = tree / name
    if not (dest / ".extracted").exists():
        if dest.exists() and any(dest.iterdir()):
            sys.exit(f"use an empty source directory: {dest}")
        dest.mkdir(parents=True, exist_ok=True)
        with tarfile.open(archive) as tf:
            for member in tf:
                _, _, member.name = member.name.partition("/")
                if member.name:
                    tf.extract(member, dest, filter="data")
        (dest / ".extracted").write_text(sha)

def edit(path, old, new, count=1):
    text = path.read_text()
    if text.count(old) == count:
        path.write_text(text.replace(old, new))
    elif text.count(new) != count:
        sys.exit(f"patch drift in {path}: {old[:72]}")

wddm = mesa / "src/freedreno/drm/wddm"
if not (mesa / ".wddm").exists():
    shutil.copytree(overlay / "overlay/src/freedreno/drm/wddm", wddm, dirs_exist_ok=True)
    subprocess.run([sys.executable, overlay / "apply_turnip_27.py", mesa], check=True)
    (mesa / ".wddm").touch()
for filename in ("adapter.h", "query.inc"):
    shutil.copy2(here / filename, wddm)

# Filter WDDM adapters before the private version escape. Then verify the
# two parameters that distinguish 730v3 from the reference 740 and WARP.
fd = wddm / "fd_wddm.c"
if '#include "query.inc"' not in fd.read_text():
    edit(fd, "static bool\nfd_wddm_probe_adapter(",
         '#include "query.inc"\n\nstatic bool\nfd_wddm_probe_adapter(')
edit(fd, "   e.nr = TOPAZGPU_NR_VERSION;\n   e.size = sizeof(struct topazgpu_version);",
     "   if (!k60_is_adapter(hAdapter)) return false;\n   e.nr = TOPAZGPU_NR_VERSION;\n"
     "   e.ret = -1;\n   e.size = sizeof(struct topazgpu_version);")
edit(fd, 'if (strncmp(v->name, "msm", 3) == 0)\n         ok = true;',
     'if (v->major == 1 && memcmp(v->name, "msm", 4) == 0)\n'
     '         ok = k60_check_gpu(pfnEscape, hAdapter, hDevice);')
edit(fd, "wddm://adreno740", "wddm://adreno730", 2)
edit(fd, "qcom,adreno-740.0", "qcom,adreno-730.2")
vk = mesa / "src/freedreno/vulkan"
edit(vk / "tu_knl.cc", "wddm://adreno740", "wddm://adreno730")
# Do not expose the 740-specific sparse image path without a matching KMD.
edit(vk / "tu_knl_drm_msm.cc",
     "device->has_sparse = device->has_set_iova && device->has_sparse_prr;",
     "device->has_sparse = false; /* K60: no partial residency */")
for rc in vk.glob("*.rc"):
    rc.write_text(rc.read_text().replace("Adreno 740 Vulkan 1.4 Turnip ICD", "K60 A730 experimental Turnip ICD"))
# Keep Mesa's FD725 table for chip 0x07030002, including its HW workaround.
devices = (mesa / "src/freedreno/common/freedreno_devices.py").read_text()
if 'GPUId(chip_id=0x07030002, name="FD725")' not in devices:
    sys.exit("Missing Adreno 730v3/725v1 entry")

kit = "10.0.28000.0"
sdk = work / "tools/sdk/c/Include" / kit
wdk = work / "tools/wdk/c/Include" / kit
compat = out / "compat"
compat.mkdir(exist_ok=True)
(compat / "dxmini.h").write_text("#pragma once\n")
for socket in ("netinet/in.h", "arpa/inet.h", "sys/socket.h"):
    path = compat / socket
    path.parent.mkdir(exist_ok=True)
    path.write_text("#pragma once\n#include <winsock2.h>\n#include <ws2tcpip.h>\n")

flags = [f"-I{tree}/dx/include", f"-I{tree}/zlib"]
flags += ["-idirafter" + str(d) for d in (sdk / "shared", sdk / "um", wdk / "shared", wdk / "km", compat)]
flags += ["-Wno-error=int-conversion", "-Wno-error=incompatible-pointer-types"]
ld = [str(out / "z/libz.a"), "-static"]
(out / "arm64.ini").write_text(f"""[binaries]
c = 'aarch64-w64-mingw32-clang'
cpp = 'aarch64-w64-mingw32-clang++'
ar = 'llvm-ar'
strip = 'llvm-strip'
windres = 'aarch64-w64-mingw32-windres'
[built-in options]
c_args = {flags!r}
cpp_args = {flags!r}
c_link_args = {ld!r}
cpp_link_args = {ld!r}
[host_machine]
system = 'windows'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
""")
