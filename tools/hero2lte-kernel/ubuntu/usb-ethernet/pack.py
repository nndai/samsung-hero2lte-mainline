#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Add the composite gadget setup to an existing hero2lte initramfs."""

import argparse
import gzip
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ramdisk import records


def entry(name, payload, mode, inode):
    name = name.encode("ascii") + b"\0"
    fields = [inode, mode, 0, 0, 1, 0, len(payload), 0, 0, 0, 0, len(name), 0]
    header = b"070701" + "".join(f"{value:08x}" for value in fields).encode() + name
    return header + bytes(-len(header) % 4) + payload + bytes(-len(payload) % 4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--charger-key", type=Path,
                        help="static ARM64 power-key gate for S-Boot charger mode")
    args = parser.parse_args()
    raw = gzip.decompress(args.baseline.read_bytes())
    contents = list(records(raw))
    names = [name for name, *_ in contents]
    if names.count("debian-init") != 1 or "ss7e-usb-gadget" in names or names[-1:] != ["TRAILER!!!"]:
        raise ValueError("Expected unmodified hero2lte initramfs with one debian-init entry")

    inode = max(int(raw[start + 6:start + 14], 16) for _, start, *_ in contents) + 1
    chunks = []
    for name, start, _, end, payload in contents:
        if name == "debian-init":
            marker = b"/bin/busybox --install -s /bin\n"
            if payload.count(marker) != 1:
                raise ValueError("Initramfs has an unexpected BusyBox setup")
            setup = b"/ss7e-usb-gadget || log_usb_failure=1\n"
            if args.charger_key:
                setup = (
                    b'mode=$(tr "\\000" "\\n" < /sys/firmware/devicetree/base/chosen/dream2lte,sboot-mode 2>/dev/null | head -n 1)\n'
                    b'if [ "$mode" = charger ]; then\n'
                    b'    printf "<6>HERO73_CHARGER waiting for a held power key\\n" > /dev/kmsg\n'
                    b'    /ss7e-charger-key || exec /request-recovery\n'
                    b'    printf "<6>HERO73_CHARGER power key accepted\\n" > /dev/kmsg\n'
                    b'else\n'
                    b'    /ss7e-charger-key --boot-led\n'
                    b'fi\n'
                ) + setup
            warning = b'[ -z "${log_usb_failure:-}" ] || printf "<3>SS7E USB gadget setup failed\\n" > /dev/kmsg\n'
            chunks.append(entry(name, payload.replace(marker, marker + setup + warning), 0o100755, inode))
        elif name == "TRAILER!!!":
            script = Path(__file__).with_name("gadget.sh").read_bytes()
            chunks.append(entry("ss7e-usb-gadget", script, 0o100755, inode + 1))
            if args.charger_key:
                binary = args.charger_key.read_bytes()
                if binary[:4] != b"\x7fELF" or binary[18:20] != b"\xb7\x00":
                    raise ValueError("Expected an ARM64 ELF for charger mode")
                chunks.append(entry("ss7e-charger-key", binary, 0o100755, inode + 2))
            chunks.append(raw[start:])
        else:
            chunks.append(raw[start:end])
    with args.output.open("xb") as output:
        output.write(gzip.compress(b"".join(chunks), mtime=0))


if __name__ == "__main__":
    main()
