#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build a local ARM64 BYDJ PE 4.0.3 desktop test ISO from extracted media."""

import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess


WIM_SHA256 = "fdea3a3e88cd81d48af1fa74e1d7de71a3d0506a241df43ce3dc7169a3a24636"
START_DIR = "/Program Files/StartAllBack"
EFI_IMAGE = "efi/microsoft/boot/efisys.bin"


def check_arm64(path):
    with path.open("rb") as file:
        if file.read(2) == b"MZ":
            file.seek(0x3C)
            file.seek(struct.unpack("<I", file.read(4))[0])
            if file.read(6) == b"PE\0\0\x64\xaa":
                return
    raise ValueError(f"Expected an ARM64 executable at {path}")


def extract(wim, name):
    return subprocess.check_output(
        ["wimlib-imagex", "extract", wim, "1", name, "--to-stdout"]
    )


def replace_once(data, old, new):
    if data.count(old) != 1:
        raise ValueError("Unexpected BYDJ PE desktop startup files")
    return data.replace(old, new)


def configure_desktop(wim, helper, work):
    # Keep the original registry file's UTF-16LE BOM and CRLF line endings.
    reg = extract(wim, f"{START_DIR}/Personalize.reg").decode("utf-16le")
    reg = replace_once(reg, '"EnableTransparency"=dword:00000001',
                       '"EnableTransparency"=dword:00000000')
    reg = replace_once(reg, '"BackgroundType"=dword:00000002',
                       '"BackgroundType"=dword:00000001')
    cmd = extract(wim, f"{START_DIR}/regedit.cmd")
    cmd = replace_once(cmd, b"\r\nexit\r\n",
                       b'\r\n"%SystemRoot%\\K60-Desktop.exe" /quiet\r\nexit\r\n')
    files = {
        f"{START_DIR}/Personalize.reg": reg.encode("utf-16le"),
        f"{START_DIR}/regedit.cmd": cmd,
        "/Windows/K60-Desktop.exe": helper.read_bytes(),
    }
    commands = []
    for dest, content in files.items():
        name = Path(dest).name
        (work / name).write_bytes(content)
        commands.append(f'add {name} "{dest}"\n')
    subprocess.run(
        ["wimlib-imagex", "update", wim, "1", "--no-acls", "--rebuild"],
        input="".join(commands), text=True, cwd=work, check=True,
    )
    subprocess.run(["wimlib-imagex", "verify", wim], check=True)
    for dest, content in files.items():
        if extract(wim, dest) != content:
            raise ValueError(f"Failed to verify {dest}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--media", type=Path, required=True)
    parser.add_argument("--helper", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True, help="New work directory")
    args = parser.parse_args()
    source, helper, work = (p.resolve() for p in (args.media, args.helper, args.output))
    if work.is_relative_to(source) or work.exists():
        parser.error("Use a new output directory outside the original media")
    check_arm64(helper)
    check_arm64(source / "efi/boot/bootaa64.efi")
    with (source / "sources/boot.wim").open("rb") as file:
        if hashlib.file_digest(file, "sha256").hexdigest() != WIM_SHA256:
            parser.error("Expected the original BYDJ PE V4.0.3 boot.wim")

    work.mkdir(parents=True)
    media = work / "media"
    (media / "sources").mkdir(parents=True)
    for directory in ("boot", "efi"):
        shutil.copytree(source / directory, media / directory)
    shutil.copyfile(source / "bootmgr.efi", media / "bootmgr.efi")
    wim = media / "sources/boot.wim"
    shutil.copyfile(source / "sources/boot.wim", wim)
    configure_desktop(wim, helper, work)
    subprocess.run([
        "xorriso", "-as", "mkisofs", "-iso-level", "3", "-J", "-V", "K60_BYDJ_PE",
        "-e", EFI_IMAGE, "-no-emul-boot", "-o", work / "K60-BYDJ-PE-Light.iso", media,
    ], check=True)


if __name__ == "__main__":
    main()
