# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Prepare WinPE to enumerate UFS with all newly discovered disks offline."""

import os
import re
import shutil
import struct
import subprocess


def set_read_only_policy(system_hive):
    try:
        import hivex
    except ImportError as error:
        raise ValueError("UFS test media requires the Python hivex bindings") from error

    def set_policy(hive, update):
        controls = [
            node for node in hive.node_children(hive.root())
            if re.fullmatch(r"ControlSet\d{3}", hive.node_name(node), re.IGNORECASE)
        ]
        if not controls:
            raise ValueError("WinPE SYSTEM hive has no control set")
        for control in controls:
            services = hive.node_get_child(control, "Services")
            partmgr = hive.node_get_child(services, "partmgr")
            mountmgr = hive.node_get_child(services, "MountMgr")
            parameters = next(
                (node for node in hive.node_children(partmgr)
                 if hive.node_name(node).casefold() == "parameters"),
                None,
            )
            if parameters is None:
                if not update:
                    raise ValueError("WinPE SAN policy was not saved")
                parameters = hive.node_add_child(partmgr, "Parameters")

            for node, name, setting in ((parameters, "SanPolicy", 3), (mountmgr, "NoAutoMount", 1)):
                value = struct.pack("<I", setting)
                if update:
                    hive.node_set_value(node, {"key": name, "t": 4, "value": value})
                elif hive.value_value(hive.node_get_value(node, name)) != (4, value):
                    raise ValueError(f"WinPE policy {name} was not saved")

    try:
        hive = hivex.Hivex(str(system_hive), write=True)
        set_policy(hive, update=True)
        hive.commit(None)
        set_policy(hivex.Hivex(str(system_hive)), update=False)
    except RuntimeError as error:
        raise ValueError(f"Could not apply the offline UFS policy to the WinPE SYSTEM hive: {error}") from error


def prepare_ufs_wim(source, probe, work):
    source = source.resolve()
    info = subprocess.check_output(
        ["wimlib-imagex", "info", str(source)], text=True, env={**os.environ, "LC_ALL": "C"},
    )
    boot_index = re.search(r"^Boot Index:\s+([1-9]\d*)$", info, re.MULTILINE)
    if boot_index is None:
        raise ValueError("UFS test media requires a WIM with a boot index")
    image = boot_index.group(1)

    subprocess.run(
        ["wimlib-imagex", "extract", str(source), image, "/Windows/System32/config/SYSTEM",
         "/Windows/INF/storufs.inf", "--no-acls"],
        cwd=work, stdout=subprocess.DEVNULL, check=True,
    )
    inf = (work / "storufs.inf").read_bytes()
    encoding = "utf-16" if inf.startswith((b"\xff\xfe", b"\xfe\xff")) else "ascii"
    if r"ACPI\QCOM24A5" not in inf.decode(encoding, errors="replace").upper():
        raise ValueError("The boot WIM's StorUFS driver does not list ACPI\\QCOM24A5")
    set_read_only_policy(work / "SYSTEM")

    shutil.copyfile(probe, work / "k60-ufs-read.exe")
    (work / "startnet.cmd").write_bytes(
        b"wpeinit\r\n"
        b"\"%SystemRoot%\\System32\\k60-ufs-read.exe\"\r\n"
        b"if errorlevel 1 pnputil /enum-devices /connected /class SCSIAdapter\r\n"
    )
    wim = work / "winpe-ufs.wim"
    shutil.copyfile(source, wim)
    commands = (
        "add SYSTEM /Windows/System32/config/SYSTEM\n"
        "add startnet.cmd /Windows/System32/startnet.cmd\n"
        "add k60-ufs-read.exe /Windows/System32/k60-ufs-read.exe\n"
    )
    subprocess.run(
        ["wimlib-imagex", "update", wim.name, image, "--no-acls", "--rebuild"],
        input=commands, text=True, cwd=work, stdout=subprocess.DEVNULL, check=True,
    )
    return wim
