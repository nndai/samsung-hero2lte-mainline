#!/usr/bin/env python3
"""Exercise the BOOT installer with applets extracted from the exact TWRP image."""

import argparse
import hashlib
import lzma
from pathlib import Path
import shlex
import stat
import struct
import subprocess
import tempfile
from zipfile import ZipFile
from boot_format import BOOTLOADER_DTBH

TOOLS = ("realpath", "sed", "tr", "mktemp", "unzip", "wc", "sha256sum",
         "head", "dd", "sync", "rm", "rmdir")
MEMBER = "META-INF/com/google/android/update-binary"


def prepare_recovery(image, root):
    data = image.read_bytes()
    lengths = struct.unpack_from("<10I", data, 8)
    kernel, ramdisk, page = lengths[0], lengths[2], lengths[7]
    if data[:8] != b"ANDROID!" or page != 2048:
        raise ValueError("unexpected recovery header")
    start = page + (kernel + page - 1) // page * page
    cpio = lzma.decompress(data[start:start + ramdisk])
    cursor = 0
    while cpio[cursor:cursor + 6] == b"070701":
        fields = [int(cpio[i:i + 8], 16) for i in range(cursor + 6, cursor + 110, 8)]
        mode, size, name_length = fields[1], fields[6], fields[11]
        cursor += 110
        name = Path(cpio[cursor:cursor + name_length - 1].decode())
        if name.name == "TRAILER!!!":
            return
        start = (cursor + name_length + 3) & ~3
        cursor = (start + size + 3) & ~3
        if not name.parts or name.parts[0] != "sbin" or ".." in name.parts:
            continue
        out = root / name
        payload = cpio[start:start + size]
        if stat.S_ISREG(mode):
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(payload)
            out.chmod(mode & 0o777)
        elif stat.S_ISLNK(mode):
            target = Path(payload.decode())
            if not target.is_absolute() and ".." not in target.parts:
                out.parent.mkdir(parents=True, exist_ok=True)
                out.symlink_to(target)
    raise ValueError("incomplete recovery CPIO")


def executable(path, text):
    path.write_text("#!/bin/sh\n" + text + "\n")
    path.chmod(0o755)


def run_case(arm, sbin, script, zip_file, original, boot, case, bootloader):
    name, model, label, valid_base, corrupt_zip, short_write, expected = case
    with tempfile.TemporaryDirectory(prefix="ss7e-boot-fixture-") as staging:
        root = Path(staging)
        block = root / "sda5"
        with block.open("wb") as stream:
            if valid_base:
                stream.write(original)
            stream.truncate(40 * 1024 * 1024)
        (root / "by-name").mkdir()
        alias = root / "by-name" / "BOOT"
        alias.symlink_to("../sda5")
        uevent = root / "uevent"
        uevent.write_text(f"PARTNAME={label}\n")

        wrappers = root / "bin"
        wrappers.mkdir()
        marker = root / "dd-called"
        for app in TOOLS:
            actual = (sbin / app).resolve(strict=True)
            command = [*arm, actual]
            if actual.name == "toybox":
                command.append(app)
            statement = f'exec {shlex.join(map(str, command))} "$@"'
            # Global sync on WSL also traverses unrelated Windows mounts.
            # Flush the filesystem holding the fixture, never change the ZIP.
            if app == "sync":
                statement = f'exec /usr/bin/sync -f {shlex.quote(str(block))}'
            if app == "dd":
                statement = f"touch {shlex.quote(str(marker))}\n" + ("exit 0" if short_write else statement)
            executable(wrappers / app, statement)
        revision = "8" if name == "wrong revision" else "9"
        loader = "OTHER" if name == "wrong bootloader" else bootloader
        executable(wrappers / "getprop", f'case "$1" in ro.boot.hw_rev) echo {revision} ;; ro.bootloader) echo {loader} ;; ro.product.device) echo {shlex.quote(model)} ;; *) exit 1 ;; esac')
        executable(wrappers / "blockdev", 'echo 41943040')

        fixture = script.replace("PATH=/sbin:/system/bin:/system/xbin:/vendor/bin",
                                 f"PATH={wrappers}:/usr/bin:/bin")
        candidates = "/dev/block/bootdevice/by-name/BOOT /dev/block/platform/155a0000.ufs/by-name/BOOT /dev/block/by-name/BOOT"
        if candidates not in fixture:
            raise AssertionError("installer partition search changed")
        fixture = fixture.replace(candidates, str(alias))
        fixture = fixture.replace("[ -b ", "[ -f ")
        fixture = fixture.replace("/sys/class/block/${resolved##*/}/uevent", str(uevent))
        installer = root / "installer"
        installer.write_text(fixture)
        archive = zip_file
        if corrupt_zip:
            archive = root / "corrupt.zip"
            with ZipFile(archive, "w") as handle:
                handle.writestr("boot.img", bytes([boot[0] ^ 1]) + boot[1:])
        result = subprocess.run([*arm, sbin / "sh", installer, "3", "0", archive],
                                capture_output=True, text=True, timeout=30)
        assert expected in result.stdout, (name, result.returncode, result.stdout, result.stderr)
        assert (result.returncode == 0) == (name == "matching BOOT")
        assert marker.exists() == (name in {"matching BOOT", "read-back failure"})
        if name == "matching BOOT":
            with block.open("rb") as stream:
                assert stream.read(len(boot)) == boot
        print(f"PASS {name}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recovery", type=Path)
    parser.add_argument("original_image", type=Path)
    parser.add_argument("zip_file", type=Path)
    parser.add_argument("--bootloader", choices=BOOTLOADER_DTBH, default="G935FXXU8EVG3")
    args = parser.parse_args()
    recovery, original_image, zip_file = (
        args.recovery.resolve(), args.original_image.resolve(), args.zip_file.resolve()
    )
    original = original_image.read_bytes()
    with ZipFile(zip_file) as handle:
        assert handle.testzip() is None
        script = handle.read(MEMBER).decode()
        boot = handle.read("boot.img")
    with tempfile.TemporaryDirectory(prefix="ss7e-twrp-arm64-") as staging:
        root = Path(staging)
        prepare_recovery(recovery, root)
        sbin = root / "sbin"
        arm = ["qemu-aarch64-static", "-L", str(root)]
        out = subprocess.check_output([*arm, sbin / "unzip", "-p", zip_file, "boot.img"])
        assert out == boot
        print(f"PASS recovery unzip -p and ZIP CRC for {zip_file.name}", flush=True)
        with zip_file.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        print("ZIP SHA-256:", digest, flush=True)
        print("Real recovery mksh and ARM64 applets, simulated BOOT file and sysfs, stubbed getprop and blockdev, host sync -f on the fixture.", flush=True)
        cases = (
            ("wrong revision", "hero2lte", "BOOT", True, False, False, "Unexpected hardware revision"),
            ("wrong bootloader", "hero2lte", "BOOT", True, False, False, "Unexpected bootloader"),
            ("matching BOOT", "hero2lte", "BOOT", True, False, False, "BOOT written and verified."),
            ("wrong model", "herolte", "BOOT", True, False, False, "Expected hero2lte."),
            ("wrong partition", "hero2lte", "RECOVERY", True, False, False, "Cannot identify BOOT."),
            ("wrong ROM baseline", "hero2lte", "BOOT", False, False, False, "Installed BOOT differs"),
            ("damaged payload", "hero2lte", "BOOT", True, True, False, "BOOT payload SHA-256 mismatch."),
            ("read-back failure", "hero2lte", "BOOT", True, False, True, "BOOT read-back mismatch."),
        )
        for case in cases:
            run_case(arm, sbin, script, zip_file, original, boot, case, args.bootloader)


if __name__ == "__main__":
    main()
