#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read a pinned mondrian firmware archive, inventory PIL and EFI lifetime.
No target access. Do not infer an authority from matching diagnostic text.
"""
from pathlib import Path
from hashlib import sha256
from struct import unpack_from
from tempfile import TemporaryDirectory
from zipfile import ZipFile
import argparse
import re
import subprocess

PIN = "f007163c9454b3ffd4a8c7df99762658ba47cb6c2719159fd44ee46516d83d5c"


def require(ok, why):
    if not ok:
        raise ValueError(why)


def audit(path, extractor):
    with path.open("rb") as src:
        import hashlib
        require(hashlib.file_digest(src, "sha256").hexdigest() == PIN, "unexpected archive")
        src.seek(0)
        with ZipFile(src) as z:
            print("mondrian OS2.0.210.0.VMNCNXM", PIN)
            for name in ("tz", "hyp", "uefisecapp", "devcfg", "xbl", "aop", "uefi"):
                blob = z.read("firmware-update/" + name + ".img")
                print(name, len(blob), sha256(blob).hexdigest())
                for tag in re.findall(rb"QC_IMAGE_VERSION_STRING=([ -~]+)", blob):
                    print("  build", tag.decode("ascii"))
                if name == "hyp":
                    print("  PIL diagnostics", sorted(set(t.decode() for t in
                          re.findall(rb"pil_[a-z_]+_api_ns", blob))))
    start = 4096
    length, = unpack_from("<Q", blob, start+32)
    require(blob[start+40:start+44] == b"_FVH" and 0 < length <= len(blob)-start, "FV")
    header, = unpack_from("<H", blob, start+48)
    require(56 <= header <= length and not header % 2 and
            not sum(unpack_from(f"<{header//2}H", blob, start)) % 65536, "FV header checksum")
    print("FV header checksum valid", start, length)
    with TemporaryDirectory() as tmp:
        fv = Path(tmp)/"stock.fv"
        fv.write_bytes(blob[start:start+length])
        log = subprocess.run([extractor, fv.name, "dump"], cwd=tmp,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=True)
        print(log.stdout.decode(errors="replace").strip())
        files = list(Path(tmp).rglob("body.bin"))
        runtime = []
        images = 0
        for file in files:
            d = file.read_bytes()
            if d[:2] != b"MZ":
                continue
            off, = unpack_from("<I", d, 60)
            if d[off:off+6] != b"PE"+bytes([0, 0, 100, 170]):
                continue
            images += 1
            if unpack_from("<H", d, off+92)[0] == 12:
                module = file.parent.parent.name.split(" ", 1)[-1]
                runtime.append(module)
                if module == "RscRtDxe":
                    require(b"ReportStatusCodeRouterRuntimeDxe.c" in d, "unknown RSC")
                if module == "SCHandlerRtDxe":
                    require(b"StatusCodeHandlerRuntimeDxe.c" in d, "unknown handler")
        require(images == 95 and len(runtime) == 10, "unexpected EFI extraction coverage")
        print("ARM64 PE images", images, "runtime", len(runtime), sorted(runtime))
        for name in ("ScmDxeLA", "PILDxe", "PILProxyDxe", "uefipil.cfg"):
            candidates = [f.read_bytes() for f in files
                          if f.parent.parent.name.endswith(" "+name)]
            if name.endswith(".cfg"):
                cfg, = [d for d in candidates if b"SubsysID" in d]
                ids = sorted(set(map(int, re.findall(rb"(?im)^[ \t]*SubsysID\s*=\s*(\d+)", cfg))))
                require(ids and 13 not in ids, "recheck PAS13 configuration")
                print(name, sha256(cfg).hexdigest(), ids)
                continue
            data, = [d for d in candidates if d.startswith(b"MZ")]
            pe, = unpack_from("<I", data, 60)
            require(data[pe:pe+6] == b"PE\0\0\x64\xaa", "not ARM64")
            subsystem, = unpack_from("<H", data, pe+92)
            require(subsystem == 11, "review runtime driver")
            print(name, sha256(data).hexdigest(), "EFI boot service driver", subsystem)
            if name == "ScmDxeLA":
                require(b"ScmArmV8ExitBootServicesHandler" in data, "check EBS")
                print("  EBS diagnostic present, persistent lease semantics unverified")
    print("No authorization generated. Static inventory cannot establish monitor guarantees.")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("archive", type=Path)
    ap.add_argument("--extractor", default="uefiextract")
    args = ap.parse_args()
    audit(args.archive, args.extractor)
