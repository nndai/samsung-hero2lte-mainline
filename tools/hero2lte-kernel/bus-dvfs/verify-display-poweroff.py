#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Verify the headless display trial after boot over SSH."""
import argparse
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="SSH destination for the S7 edge")
    parser.add_argument("--known-hosts", required=True, type=Path)
    parser.add_argument("--media", action="store_true")
    parser.add_argument("--log", required=True, type=Path)
    args = parser.parse_args()

    ssh = [
        "ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
        "-o", f"UserKnownHostsFile={args.known_hosts}", "-o", "ConnectTimeout=5",
        args.host,
    ]
    checks = [
        ("kernel", ["uname", "-r"]),
        ("boot_id", ["cat", "/proc/sys/kernel/random/boot_id"]),
        ("root", ["findmnt", "-n", "-o", "SOURCE,FSTYPE,OPTIONS", "/"]),
        ("wifi", ["cat", "/sys/class/net/wlp1s0/carrier"]),
        ("docker", ["systemctl", "is-active", "docker"]),
        ("boot_log", ["sudo", "-n", "dmesg"]),
    ]
    if args.media:
        checks.append(("ufs_direct", ["sudo", "-n", "dd", "if=/dev/dm-0", "of=/dev/null",
                                      "iflag=direct", "bs=1M", "count=4", "status=none"]))
    values = {}
    with args.log.open("w", encoding="utf-8") as log:
        for name, command in checks:
            result = subprocess.run(
                [*ssh, *command], capture_output=True, text=True, errors="replace",
                timeout=20, check=False,
            )
            value = result.stdout.strip()
            log.write(f"[{name}] exit={result.returncode}\n{value}\n{result.stderr}")
            log.flush()
            if result.returncode:
                raise SystemExit(f"{name}: exit {result.returncode}. See {args.log}")
            values[name] = value

    markers = (
        "hero2lte-disp: panel asleep, DSIM in ULPS, DECON stopped",
        "hero2lte-disp: DISP1=0x0/0x0 DISP0=0x0/0x0",
    )
    if args.media:
        domains = ("CAM0", "CAM1", "ISP0", "ISP1", "MFC", "MSCL", "AUD")
        markers += ("hero_g3d: G3D off verified at PMU",)
        markers += tuple(f"hero_media: {name} off verified" for name in domains)
    if not all(marker in values["boot_log"] for marker in markers):
        raise SystemExit(f"Complete display power-off was not confirmed. See {args.log}")
    if "hero2lte-disp: shutdown failed" in values["boot_log"]:
        raise SystemExit(f"Display shutdown reported an error. See {args.log}")
    if " rw," not in values["root"] or values["wifi"] != "1" or values["docker"] != "active":
        raise SystemExit(f"Ubuntu root, Wi-Fi or Docker check failed. See {args.log}")
    print(f"PASS {values['kernel']} · {values['root']} · {values['boot_id']}")
    print("DISP0 and DISP1 off, Wi-Fi connected, Docker active")
    if args.media:
        print("All eight multimedia domains off, UFS direct read passed")


if __name__ == "__main__":
    main()
