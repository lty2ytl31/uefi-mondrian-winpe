#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pack the Mondrian WinPE firmware and ARM64 WinPE media for fastboot boot."""

import argparse
import gzip
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import tomllib
import zlib


ROOT = Path(__file__).resolve().parents[1]
SECTOR_BYTES = 512
PAGE_BYTES = 4096
DISK_HEADER = struct.Struct("<8sIIQI")
GPT_FORMAT = 2
ESP_START = 2048
GPT_TAIL_SECTORS = 40  # Backup GPT entries, header, and 4 KiB alignment.
# The ABL staging window is 253 MiB and also holds vendor_boot and the DTB.
MAX_RAMDISK_BYTES = 224 * 1024 * 1024


def media_path(directory, relative):
    for component in Path(relative).parts:
        match = next(
            (entry for entry in directory.iterdir() if entry.name.casefold() == component.casefold()),
            None,
        )
        if match is None:
            raise FileNotFoundError(f"Missing WinPE media entry {directory / component}")
        directory = match
    return directory


def check_arm64_executable(path):
    with path.open("rb") as file:
        dos_header = file.read(64)
        if len(dos_header) != 64 or dos_header[:2] != b"MZ":
            raise ValueError(f"{path} has no PE header")
        file.seek(struct.unpack_from("<I", dos_header, 60)[0])
        if file.read(6) != b"PE\0\0\x64\xaa":
            raise ValueError(f"{path} is not an ARM64 executable")


def build_fat(media, disk, wim):
    check_arm64_executable(media_path(media, "EFI/BOOT/BOOTAA64.EFI"))
    bcd = media_path(media, "EFI/Microsoft/Boot/BCD")
    sdi = media_path(media, "Boot/boot.sdi")
    for path, magic in ((bcd, b"regf"), (sdi, b"$SDI"), (wim, b"MSWIM\0\0\0")):
        with path.open("rb") as file:
            if file.read(len(magic)) != magic:
                raise ValueError(f"Invalid WinPE media file {path}")

    efi = media_path(media, "EFI")
    boot = media_path(media, "Boot")
    data_bytes = wim.stat().st_size
    data_bytes += sum(
        path.stat().st_size
        for directory in (efi, boot)
        for path in directory.rglob("*")
        if path.is_file()
    )
    # Reserve room for the two FATs and round the disk to a 4 KiB boundary.
    disk_bytes = max(36 * 1024 * 1024, data_bytes + max(1024 * 1024, data_bytes // 32))
    disk_bytes = (disk_bytes + PAGE_BYTES - 1) // PAGE_BYTES * PAGE_BYTES
    ramdisk_bytes = disk_bytes + (ESP_START + GPT_TAIL_SECTORS) * SECTOR_BYTES + PAGE_BYTES
    if ramdisk_bytes > MAX_RAMDISK_BYTES:
        raise ValueError(f"WinPE needs a {ramdisk_bytes / 2**20:.1f} MiB RAM disk. "
                         "Use an ARM64 WinPE media tree that fits the 224 MiB ABL budget.")

    subprocess.run(
        ["mformat", "-i", str(disk), "-C", "-F", "-c", "1", "-T",
         str(disk_bytes // SECTOR_BYTES), "-H", str(ESP_START), "-v", "K60WINPE", "::"],
        check=True,
    )
    subprocess.run(["mcopy", "-i", str(disk), "-s", str(efi), str(boot), "::/"], check=True)
    subprocess.run(["mmd", "-i", str(disk), "::/sources"], check=True)
    subprocess.run(["mcopy", "-i", str(disk), str(wim), "::/sources/boot.wim"], check=True)


def build_gpt(fat, disk):
    esp_end = ESP_START + fat.stat().st_size // SECTOR_BYTES - 1
    with disk.open("wb") as image:
        image.truncate((esp_end + 1 + GPT_TAIL_SECTORS) * SECTOR_BYTES)
    subprocess.run(
        ["sgdisk", "--clear", f"--new=1:{ESP_START}:{esp_end}", "--typecode=1:ef00",
         "--change-name=1:WinPE", str(disk)],
        stdout=subprocess.DEVNULL, check=True,
    )
    with disk.open("r+b") as image, fat.open("rb") as source:
        image.seek(ESP_START * SECTOR_BYTES)
        shutil.copyfileobj(source, image)


def tag_disk(disk, ramdisk):
    size = disk.stat().st_size
    crc = 0
    with disk.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            crc = zlib.crc32(chunk, crc)
        source.seek(0)
        with ramdisk.open("wb") as payload:
            payload.write(DISK_HEADER.pack(b"MONDRIAN", GPT_FORMAT, PAGE_BYTES, size, crc).ljust(PAGE_BYTES, b"\0"))
            shutil.copyfileobj(source, payload)


def build_image(firmware, media, output, ufs_probe=None):
    config = tomllib.loads((ROOT / "Resources/Configs/mondrian.toml").read_text())
    base, size = (config["uefi_fd"][key] for key in ("base", "size"))
    shim = (ROOT / "BootShim/BootShim.bin").read_bytes()
    fd = firmware.read_bytes()
    if len(fd) != size or struct.unpack_from("<QQ", shim, 8) != (base, len(shim) + size):
        raise ValueError("The K60 BootShim and firmware FD must match the configured address and size")

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mondrian-winpe-", dir=output.parent) as temporary:
        scratch = Path(temporary)
        fat = scratch / "winpe.fat"
        disk = scratch / "winpe.gpt"
        ramdisk = scratch / "ramdisk"
        kernel = scratch / "kernel"
        image = scratch / "boot.img"
        media = media.resolve()
        wim = media_path(media, "sources/boot.wim")
        if ufs_probe is not None:
            from winpe_ufs import prepare_ufs_wim

            check_arm64_executable(ufs_probe)
            wim = prepare_ufs_wim(wim, ufs_probe, scratch)
        build_fat(media, fat, wim)
        build_gpt(fat, disk)
        tag_disk(disk, ramdisk)
        dtb = (ROOT / "Resources/DTBs/mondrian.dtb").read_bytes()
        kernel.write_bytes(gzip.compress(shim + fd, mtime=0) + dtb)
        subprocess.run(
            [sys.executable, str(ROOT / "Resources/Scripts/mkbootimg.py"),
             "--header_version", str(config["boot_image"]["header_version"]),
             "--kernel", str(kernel), "--ramdisk", str(ramdisk), "-o", str(image)],
            check=True,
        )
        image.replace(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--media", required=True, type=Path, help="ARM64 WinPE media directory")
    parser.add_argument("--ufs-probe", type=Path,
                        help="ARM64 probe executable for the offline, read-only UFS profile")
    parser.add_argument("--fd", type=Path, help="Override the firmware FD for the selected profile")
    parser.add_argument("-o", "--output", type=Path)
    args = parser.parse_args()
    profile = "mondrianWinPeUfsPkg" if args.ufs_probe else "mondrianWinPePkg"
    name = "mondrian-winpe-ufs.img" if args.ufs_probe else "mondrian-winpe.img"
    firmware = args.fd or ROOT / "Build" / profile / "DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd"
    output = args.output or ROOT / "out" / name
    try:
        build_image(firmware, args.media, output, args.ufs_probe)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")
    print(f"{output} ({output.stat().st_size / 2**20:.1f} MiB)")


if __name__ == "__main__":
    main()
