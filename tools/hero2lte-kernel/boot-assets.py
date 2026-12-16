#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Extract verified S-Boot assets or assemble an offline BOOT image."""

import argparse
import gzip
import hashlib
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "hero2lte-ram/support"))

from boot_format import (BOOT_LIMIT, BOOTLOADER_DTBH, Boot, arm64_image, boot_prefix,
                         parse_boot, replace_kernel)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def extract(source, expected_sha, bundle, bootloader):
    full = source.read_bytes()
    if len(full) != BOOT_LIMIT or digest(full) != expected_sha:
        raise ValueError("expected the hash and size of a verified full BOOT dump")
    prefix = boot_prefix(full)
    boot = parse_boot(prefix)
    if digest(boot.dtb) != BOOTLOADER_DTBH[bootloader] or replace_kernel(boot, boot.kernel) != prefix:
        raise ValueError("unexpected DTBH or Samsung BOOT round-trip mismatch")
    (bundle / "sboot-header.bin").write_bytes(boot.header)
    (bundle / "sboot.dtbh").write_bytes(boot.dtb)


def assemble(bundle, initramfs, output, bootloader):
    header = bytearray((bundle / "sboot-header.bin").read_bytes())
    dtbh = (bundle / "sboot.dtbh").read_bytes()
    shim = (bundle / "shim.bin").read_bytes()
    image = (bundle / "Image").read_bytes()
    runtime = (bundle / "shim.dtb").read_bytes()
    second_addr = 0x10f00000 if bootloader == "G935FXXU8ETI2" else 0
    if (len(header) != 2048 or header[:8] != b"ANDROID!" or
            struct.unpack_from("<4I", header, 24) != (0, second_addr, 0x10000100, 2048) or
            struct.unpack_from("<I", header, 40)[0] != len(dtbh) or digest(dtbh) != BOOTLOADER_DTBH[bootloader]):
        raise ValueError("unexpected header or DTBH for SM-G935F rev 9")
    offset, size, flags = arm64_image(image)
    shim_offset, _, shim_flags = arm64_image(shim)
    if ((offset, flags) != (0, 0xa) or (shim_offset, shim_flags) != (0x80000, 0xa) or
            0x80200000 + size >= 0x89000000 or 0x80080000 + len(shim) >= 0x89000000):
        raise ValueError("Image or shim violates the checked S-Boot load layout")
    if shim.count(image) != 1 or shim.count(runtime) != 1:
        raise ValueError("shim does not embed the exact Image and runtime DTB")

    if not 0 < initramfs.stat().st_size < 16 * 1024 * 1024:
        raise ValueError("expected a gzip initramfs smaller than 16 MiB")
    ramdisk = initramfs.read_bytes()
    with gzip.open(initramfs, "rb") as archive:
        if archive.read(6) != b"070701":
            raise ValueError("expected a gzip-compressed newc archive")
        while archive.read(1024 * 1024):
            pass
    struct.pack_into("<I", header, 16, len(ramdisk))
    boot = replace_kernel(Boot(bytes(header), shim, ramdisk, dtbh, 2048), shim)
    parsed = parse_boot(boot)
    if len(boot) >= BOOT_LIMIT or parsed[1:4] != (shim, ramdisk, dtbh):
        raise ValueError("assembled BOOT failed layout or payload validation")
    with output.open("xb") as stream:
        stream.write(boot)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    extract_parser = sub.add_parser("extract")
    extract_parser.add_argument("source", type=Path)
    extract_parser.add_argument("expected_sha")
    extract_parser.add_argument("bundle", type=Path)
    image_parser = sub.add_parser("image")
    image_parser.add_argument("bundle", type=Path)
    image_parser.add_argument("initramfs", type=Path)
    image_parser.add_argument("output", type=Path)
    for command in (extract_parser, image_parser):
        command.add_argument("--bootloader", choices=BOOTLOADER_DTBH, default="G935FXXU8EVG3")
    args = parser.parse_args()
    try:
        if args.command == "extract":
            extract(args.source, args.expected_sha, args.bundle, args.bootloader)
        else:
            assemble(args.bundle, args.initramfs, args.output, args.bootloader)
    except (OSError, EOFError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
