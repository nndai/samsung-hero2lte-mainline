#!/usr/bin/env python3
"""Create an installer with exact start and payload BOOT hashes."""
import hashlib
from boot_format import BOOTLOADER_DTBH
from pathlib import Path
from zipfile import ZipFile, ZipInfo

support = Path(__file__).resolve().parent
meta = "META-INF/com/google/android"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def installer(output, name, base, target, *, bootloader="G935FXXU8EVG3"):
    if bootloader not in BOOTLOADER_DTBH:
        raise ValueError("unsupported bootloader")
    script = (support / "update-binary.in").read_text()
    guards = f"""[ "$(getprop ro.boot.hw_rev)" = 9 ] || abort "Unexpected hardware revision."
[ "$(getprop ro.bootloader)" = {bootloader} ] || abort "Unexpected bootloader."
"""
    if script.count("\nbootdev=\n") != 1:
        raise ValueError("BOOT installer template changed")
    script = script.replace("\nbootdev=\n", "\n" + guards + "bootdev=\n")
    script = script.replace("the 2026-11-26 ROM template", "the expected start image")
    script = script.replace("the verified LineageOS 24 kernel", name)
    for tag, data in (("BASE", base), ("PAYLOAD", target)):
        script = script.replace(f"@{tag}_SIZE@", str(len(data)))
        script = script.replace(f"@{tag}_SHA@", sha(data))
    path = output / (name + ".zip")
    with ZipFile(path, "x") as archive:
        for filename, data, mode in (
            ("boot.img", target, 0o100644),
            (f"{meta}/update-binary", script.encode(), 0o100755),
            (f"{meta}/updater-script", b"# BOOT only\n", 0o100644),
        ):
            info = ZipInfo(filename)
            info.create_system = 3
            info.external_attr = mode << 16
            archive.writestr(info, data)
    with ZipFile(path) as archive:
        if archive.testzip() or archive.read("boot.img") != target:
            raise ValueError("ZIP validation failed")
