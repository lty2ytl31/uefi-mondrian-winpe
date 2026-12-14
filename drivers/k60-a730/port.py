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
for filename in ("adapter.h", "query.inc", "sync_wire.h", "binary.inc", "ib_wire.h", "ib_send.inc"):
    shutil.copy2(here / filename, wddm)

# Restrict the WDDM transport to the negotiated K60 command channel.
fd = wddm / "fd_wddm.c"
if '#include "query.inc"' not in fd.read_text():
    edit(fd, "static bool\nfd_wddm_probe_adapter(",
         '#include "query.inc"\n\nstatic bool\nfd_wddm_probe_adapter(')

def splice(start, end, replacement):
    text = fd.read_text()
    if text.count(start) != 1:
        sys.exit(f"missing or ambiguous WDDM anchor {start!r}")
    a = text.index(start) + len(start)
    b = text.index(end, a)
    fd.write_text(text[:a] + replacement + text[b:])

splice("fd_wddm_probe_adapter(PFND3DKMT_ESCAPE pfnEscape, D3DKMT_HANDLE hAdapter, "
       "D3DKMT_HANDLE hDevice)\n{\n", "\n}",
       "   return k60_is_adapter(hAdapter) && k60_check_gpu(pfnEscape, hAdapter, hDevice);")
# c33f57b fd_wddm.c:128-214,623-674,731-751,786-788,933-939.
# No A740 telemetry submissions, four-ring priority override or synthetic
# sync capability. Preserve the caller's priority and the KMD's errno.
for first, last in (("/* Fire-and-forget Node", "static int\nfd_wddm_kmt_escape("),
                    ("/* Standard WDDM process GPU scheduling", "static int\nesc("),
                    ("   /* Fallback for older KMD", "   *value = 0;"),
                    (" else if (nr == DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT &&",
                     "\n      }\n   } else {\n      ret = -EIO;")):
    text = fd.read_text()
    if first in text:
        a = text.index(first)
        fd.write_text(text[:a] + text[text.index(last, a):])
splice("   if (!fn)\n      return -EBADF;\n", "   if (ret == 0) {\n         if (nr ==",
       """
   union {
      struct topazgpu_escape e;
      uint64_t align8;
   } pkt = {0};
   pkt.e.magic = TOPAZGPU_ESC_MAGIC;
   pkt.e.nr = nr;
   pkt.e.size = size;
   pkt.e.ret = -EIO;
   if (size) memcpy(pkt.e.data, data, size);
   int ret = fn(ctx, &pkt.e, sizeof(pkt.e));
   if (ret == 0 && k60_envelope(&pkt.e, nr, size) &&
       pkt.e.ret <= 0 && pkt.e.ret >= -4095) {
      ret = pkt.e.ret;
      if (ret == 0 && size) memcpy(data, pkt.e.data, size);
   """)
edit(fd, "size > TOPAZGPU_ESC_MAX_DATA)\n      return -EINVAL;",
     "size > TOPAZGPU_ESC_MAX_DATA || (size && !data))\n      return -EINVAL;")
splice("   int ret = esc(fd, TOPAZGPU_NR_GET_CAP, &req, sizeof(req));\n",
       "   if (ret == 0) {\n      *value = req.value;",
       "   if (ret == 0 && (req.capability != capability ||\n"
       "       ((capability == DRM_CAP_SYNCOBJ || capability == DRM_CAP_SYNCOBJ_TIMELINE) &&\n"
       "        req.value > 1))) ret = -EIO;\n")
# The stock array ioctls contain raw user addresses. Replace the binary
# operations with the bounded, device-local wire format. No FD sharing.
text = fd.read_text()
if '#include "binary.inc"' not in text:
    a = text.index("int\ndrmSyncobjCreate(")
    b = text.index("int\ndrmSyncobjHandleToFD(", a)
    c = text.index("int\ndrmSyncobjWait(", b)
    d = text.index("int\ndrmSyncobjTimelineSignal(", c)
    fd.write_text(text[:a] + '#include "binary.inc"\n\n' + text[b:c] + text[d:])
edit(fd, "wddm://adreno740", "wddm://adreno730", 2)
edit(fd, "qcom,adreno-740.0", "qcom,adreno-730.2")
vk = mesa / "src/freedreno/vulkan"
for path, filename in ((fd, "ib_send.inc"), (vk / "tu_clear_blit.cc", "ib_turnip.inc")):
    shutil.copy2(here / filename, path.parent / filename)
    shutil.copy2(here / "ib_wire.h", path.parent / "ib_wire.h")
    if filename not in path.read_text():
        text = path.read_text()
        if path.parent == vk:
            # External R2D recording has no debug renderpass to inject.
            start = text.index("r2d_setup_common(struct tu_cmd_buffer")
            pos = text.index("if (!cmd->state.pass &&", start)
            text = text[:pos] + text[pos:].replace("if (!cmd->state.pass &&", "if (cmd && !cmd->state.pass &&", 1)
        path.write_text(text + '\n#include "' + filename + '"\n')
# Mesa normally implements pending waits on binary-only drivers through
# Linux sync_file exports. K60 has direct WAIT_AVAILABLE and no such FDs.
runtime = mesa / "src/vulkan/runtime/vk_drm_syncobj.c"
if "K60_INLINE_PENDING" not in runtime.read_text():
    edit(runtime, "   if ((wait_flags & VK_SYNC_WAIT_PENDING) &&\n"
                  "       !(waits[0].sync->type->features & VK_SYNC_FEATURE_TIMELINE)) {",
         "#ifndef FD_WDDM /* K60_INLINE_PENDING */\n"
         "   if ((wait_flags & VK_SYNC_WAIT_PENDING) &&\n"
         "       !(waits[0].sync->type->features & VK_SYNC_FEATURE_TIMELINE)) {")
    edit(runtime, "   /* Syncobj timeouts are signed */",
         "#endif\n   /* Syncobj timeouts are signed */")
    edit(runtime, "   } else if (wait_flags & VK_SYNC_WAIT_PENDING) {",
         "#ifdef FD_WDDM\n"
         "   } else if ((wait_flags & VK_SYNC_WAIT_PENDING) && !has_timeline) {\n"
         "      err = device->sync->wait(device->sync, handles, wait_count, abs_timeout_ns,\n"
         "                               syncobj_wait_flags | DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE,\n"
         "                               NULL);\n"
         "#endif\n   } else if (wait_flags & VK_SYNC_WAIT_PENDING) {")
    edit(runtime, "   err = sync->wait(sync, &syncobj, 1, 0,",
         "#ifdef FD_WDDM\n"
         "   type.import_opaque_fd = NULL;\n   type.export_opaque_fd = NULL;\n"
         "   type.import_sync_file = NULL;\n   type.export_sync_file = NULL;\n"
         "#endif\n   err = sync->wait(sync, &syncobj, 1, 0,")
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
