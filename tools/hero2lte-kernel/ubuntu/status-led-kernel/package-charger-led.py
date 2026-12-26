#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Update early LEDs in an existing hero2lte BOOT image and build rollback."""
import argparse
import gzip
from pathlib import Path
import struct
import sys

UBUNTU = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(UBUNTU), str(UBUNTU / "usb-ethernet"),
                str(UBUNTU.parents[1] / "hero2lte-ram" / "support")]
from boot_format import BOOT_LIMIT, BOOTLOADER_DTBH, Boot, boot_prefix, parse_boot, replace_kernel
from pack import entry
from package import installer, sha
from ramdisk import records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("charger_key", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--sha256", required=True)
    parser.add_argument("--bootloader", default="G935FXXU8EVG3", choices=BOOTLOADER_DTBH)
    args = parser.parse_args()

    baseline = args.baseline.read_bytes()
    if len(baseline) != BOOT_LIMIT or sha(baseline) != args.sha256:
        raise ValueError("BOOT baseline hash or size mismatch")
    boot = parse_boot(boot_prefix(baseline))
    # The verified on-device BOOT can retain a DTBH from another ROM build.
    # Keep its exact bytes and validate the S-Boot version separately in TWRP.
    if sha(boot.dtb) not in BOOTLOADER_DTBH.values():
        raise ValueError("Unrecognized Samsung DTBH")
    helper = args.charger_key.read_bytes()
    if helper[:6] != b"\x7fELF\x02\x01" or helper[18:20] != b"\xb7\x00":
        raise ValueError("Expected a little-endian ARM64 charger helper")

    raw = gzip.decompress(boot.ramdisk)
    archive = list(records(raw))
    names = [name for name, *_ in archive]
    if names.count("debian-init") != 1 or names.count("ss7e-charger-key") != 1:
        raise ValueError("Unexpected charger initramfs layout")

    marker = b'fi\n/ss7e-usb-gadget || log_usb_failure=1\n'
    new_init = b'else\n    /ss7e-charger-key --boot-led\n' + marker
    chunks = []
    for name, start, _, end, data in archive:
        if name not in ("debian-init", "ss7e-charger-key"):
            chunks.append(raw[start:end])
            continue
        if name == "debian-init":
            if data.count(marker) != 1 or b"/ss7e-charger-key ||" not in data:
                raise ValueError("Charger gate or USB setup does not match")
            if new_init not in data:
                data = data.replace(marker, new_init)
        else:
            data = helper
        inode = int(raw[start + 6:start + 14], 16)
        chunks.append(entry(name, data, 0o100755, inode))

    ramdisk = gzip.compress(b"".join(chunks), mtime=0)
    header = bytearray(boot.header)
    struct.pack_into("<I", header, 16, len(ramdisk))
    payload = replace_kernel(Boot(header, boot.kernel, ramdisk, boot.dtb, boot.page),
                             boot.kernel)
    if len(payload) >= BOOT_LIMIT or parse_boot(payload)[1:4] != (boot.kernel, ramdisk, boot.dtb):
        raise ValueError("Repacked image would change the kernel or DTBH")
    expected = payload + baseline[len(payload):]
    args.output.mkdir(parents=True)
    (args.output / "expected-full.img").write_bytes(expected)
    installer(args.output, "ss7e-charger-led-BOOT-only", baseline, payload,
              bootloader=args.bootloader)
    installer(args.output, "ss7e-charger-led-rollback", expected, baseline,
              bootloader=args.bootloader)
    print("Expected full BOOT SHA-256", sha(expected))


if __name__ == "__main__":
    main()
