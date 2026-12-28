#!/usr/bin/env python3
"""Assemble the EVG3/#29 switch ZIPs from known, verified BOOT payloads."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile


ANDROID = "Android-EVG3-NoRung-LDO34.zip"
UBUNTU = "Ubuntu-7.3-29-UFS.zip"
ANDROID_HASH = "6c95eb7ac49d0e73ad06548f953f9705a7d18f5e5b72cbfe0c17dd7e6b774c72"
UBUNTU_HASH = "0635fe017d2690991a0763b05217dbfc429f74d9760814d3d133561185f4f082"
PREVIOUS_HASH = "c01afbfa006810d69a5d6473d29aab81a8416641a193feb9d2ec5e82bf8eac1d"
TEMPLATES = {
    ANDROID: "6ddb5422b8f0071c0dba8cf296118b636a46377976f58351aced87cd94cbb488",
    "Ubuntu-7.3-Coord28-UFS.zip": "6e7025b75b275bfa7e3aac212c653008ce4578ecb03fce5c4cff155e8e449a65",
}
BOOT_SIZE = 40 * 1024 * 1024
UPDATER = "META-INF/com/google/android/update-binary"
CASE = re.compile(r'(case "\$\{current%% \*\}" in )[0-9a-f|]+(\))')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def verify_boot(payload, expected):
    if len(payload) != BOOT_SIZE or digest(payload) != expected:
        raise ValueError(f"Unexpected BOOT payload, expected SHA-256 {expected}")


def package(template, target, expected, replacement=None):
    with ZipFile(template) as source:
        original = source.read("boot.img")
        verify_boot(original, PREVIOUS_HASH if replacement is not None else expected)
        updater = source.read(UPDATER).decode()
        if replacement is not None:
            updater = updater.replace(PREVIOUS_HASH, expected)
            updater = updater.replace("Ubuntu-7.3-Coord28-UFS", target.stem)
        allowed = "|".join((ANDROID_HASH, UBUNTU_HASH, PREVIOUS_HASH))
        updater, count = CASE.subn(lambda match: match[1] + allowed + match[2], updater)
        updater = updater.replace(
            '[ "$capacity" -ge 41943040 ] && [ "$capacity" -ge 41943040 ]',
            '[ "$capacity" = 41943040 ]',
        )
        if count != 1 or updater.count(expected) != 3 or 'resolved##*/' not in updater:
            raise ValueError(f"Unexpected BOOT checks in {template}")
        if expected == ANDROID_HASH and "blockdev --setro" not in updater:
            raise ValueError("EVG3 installer is missing its SYSTEM protection")
        subprocess.run(["sh", "-n"], input=updater.encode(), check=True)
        with ZipFile(target, "w") as output:
            output.writestr(source.getinfo("boot.img"), replacement if replacement is not None else original)
            output.writestr(source.getinfo(UPDATER), updater.encode())
            script = UPDATER.removesuffix("update-binary") + "updater-script"
            output.writestr(source.getinfo(script), source.read(script))
    with ZipFile(target) as output:
        if output.testzip() is not None:
            raise ValueError(f"Corrupt archive: {target}")
        verify_boot(output.read("boot.img"), expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("previous_pair", type=Path, help="directory containing the verified #28 switch pair")
    parser.add_argument("ubuntu_29_zip", type=Path, help="verified #29 BOOT ZIP")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with ZipFile(args.ubuntu_29_zip) as archive:
        boot = archive.read("boot.img")
    verify_boot(boot, UBUNTU_HASH)
    args.output.mkdir(parents=True, exist_ok=True)
    android = args.output / ANDROID
    ubuntu = args.output / UBUNTU
    manifest = args.output / "SHA256SUMS"
    if any(path.exists() for path in (android, ubuntu, manifest)):
        raise FileExistsError("Choose an output directory without existing switch ZIPs")
    for name, checksum in TEMPLATES.items():
        if digest((args.previous_pair / name).read_bytes()) != checksum:
            raise ValueError(f"Unexpected template ZIP SHA-256: {name}")
    with TemporaryDirectory(dir=args.output) as staging:
        staged = Path(staging)
        package(args.previous_pair / ANDROID, staged / ANDROID, ANDROID_HASH)
        package(args.previous_pair / "Ubuntu-7.3-Coord28-UFS.zip", staged / UBUNTU, UBUNTU_HASH, boot)
        checksums = []
        for path in (android, ubuntu):
            item = staged / path.name
            checksums.append(f"{digest(item.read_bytes())}  {path.name}\n")
            item.rename(path)
        manifest.write_text("".join(checksums))


if __name__ == "__main__":
    main()
