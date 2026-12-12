#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build a full BYDJ PE test ISO with a one-minute or disabled display timer."""

import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess


ORIGINAL = "fdea3a3e88cd81d48af1fa74e1d7de71a3d0506a241df43ce3dc7169a3a24636"
REG = "/Program Files/StartAllBack/StartAllBack.reg"
VIDEOIDLE = r"7516b95f-f776-4464-8c53-06167f40cc99\3c0bc021-c8a8-4e07-a973-6b14cbcb2b7e"
SCHEMES = ("381b4222-f694-41f0-9685-ff5bb260df2e", "8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c")


def display_only(raw, idle_seconds):
    lines = raw.decode("utf-16le").splitlines(keepends=True)
    expected = {(scheme, power) for scheme in SCHEMES for power in ("AC", "DC")}
    prefix = r"HKEY_LOCAL_MACHINE\SYSTEM\ControlSet001\Control\Power\User\PowerSchemes"
    sections = {f"[{prefix}\\{scheme}\\{VIDEOIDLE}]": scheme for scheme in SCHEMES}
    current = None
    for i, line in enumerate(lines):
        if line.startswith("["):
            current = sections.get(line.rstrip())
        elif current:
            match = re.fullmatch(r'"(AC|DC)SettingIndex"=dword:0000012c', line.rstrip())
            if match:
                expected.remove((current, match[1]))
                lines[i] = line.replace("0000012c", f"{idle_seconds:08x}")
    if expected:
        raise ValueError("Missing VIDEOIDLE settings in BYDJ PE")
    return "".join(lines).encode("utf-16le")


def read_reg(wim):
    return subprocess.check_output(["wimlib-imagex", "extract", wim, "1", REG, "--to-stdout"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--media", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument(
        "--idle-seconds", type=int, choices=(0, 60), default=0,
        help="Set the AC and DC display timeout in seconds (default: 0, always on)",
    )
    args = parser.parse_args()
    source, work = args.media.resolve(), args.output.resolve()
    if work.exists() or work.is_relative_to(source):
        parser.error("Choose a new output directory outside the original media")
    original = source / "sources/boot.wim"
    with original.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != ORIGINAL:
            parser.error("Expected the original ARM64 BYDJ PE V4.0.3 boot.wim")
    changed = display_only(read_reg(original), args.idle_seconds)
    variant = "DisplayOn" if args.idle_seconds == 0 else f"Display{args.idle_seconds}s"
    work.mkdir(parents=True)
    media = work / "media"
    shutil.copytree(source, media, copy_function=shutil.copyfile)
    wim = media / "sources/boot.wim"
    (work / "StartAllBack.reg").write_bytes(changed)
    subprocess.run(
        ["wimlib-imagex", "update", wim, "1", "--no-acls", "--rebuild", "--check"],
        input=f'add StartAllBack.reg "{REG}"\n', text=True, cwd=work, check=True,
    )
    subprocess.run(["wimlib-imagex", "verify", wim], check=True)
    if read_reg(wim) != changed:
        raise ValueError("Updated registry import failed verification")
    subprocess.run([
        "xorriso", "-as", "mkisofs", "-iso-level", "3", "-J", "-V", "K60_BYDJ_PE",
        "-e", "efi/microsoft/boot/efisys.bin", "-no-emul-boot",
        "-o", work / f"K60-BYDJ-PE-Full-{variant}.iso", media,
    ], check=True)


if __name__ == "__main__":
    main()
