#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the headless idle profile on a booted hero2lte with Wi-Fi up."""

import argparse
import hashlib
import mmap
import os
from pathlib import Path
import subprocess
import tempfile
import time


UFS = Path("/sys/bus/platform/devices/155a0000.ufs")
LINK = Path("/sys/bus/pci/devices/0000:01:00.0/link")
STATS = Path("/sys/kernel/debug/ufshcd/155a0000.ufs/stats")
SIZE = 4 * 1024 * 1024


def expect(path, wanted):
    value = path.read_text().strip()
    if value != wanted:
        raise RuntimeError(f"{path} returned {value!r}, expected {wanted!r}")


def disk_health():
    expect(Path("/sys/fs/ext4/sda19/errors_count"), "0")
    counters = STATS.read_text().splitlines()
    if not counters or any(int(line.rsplit(":", 1)[-1]) for line in counters):
        raise RuntimeError(counters)


def health():
    disk_health()
    expect(UFS / "auto_hibern8", "20000")
    expect(UFS / "rpm_lvl", "0")
    expect(UFS / "rpm_target_link_state", "ACTIVE")
    expect(UFS / "power/control", "auto")
    expect(LINK / "l1_aspm", "1")
    expect(LINK / "clkpm", "1")
    log = subprocess.check_output(["dmesg"], text=True)
    for line in log.splitlines():
        if "155a0000.ufs" in line and "failed" in line.lower():
            raise RuntimeError(line)
    if "hero_media: gated " not in log or "hero_media: gated 0 " in log:
        raise RuntimeError("media clocks were not gated")
    ps = subprocess.check_output(["iw", "dev", "wlp1s0", "get", "power_save"], text=True)
    if ps.strip() != "Power save: on":
        raise RuntimeError(ps)
    host = Path("/sys/module/pci_exynos8890_hero/parameters")
    units = ["ss7e-mif-dvfs"]
    if (host / "kernel_recovery").exists() and (host / "kernel_recovery").read_text().strip() == "Y":
        status = (host / "wifi_status").read_text()
        if "host=1 ready=1 profile=3" not in status or "blocked=0 pending=0" not in status:
            raise RuntimeError(status)
        expect(host / "failures", "0")
        if not subprocess.run(["systemctl", "is-active", "--quiet", "ss7e-wifi-recovery"]).returncode:
            raise RuntimeError("Duplicate Wi-Fi recovery")
    else:
        units.append("ss7e-wifi-recovery")
    for unit in units:
        subprocess.run(["systemctl", "is-active", "--quiet", unit], check=True)
    if "active=1" not in Path("/sys/module/hero_bus/parameters/mif_auto").read_text():
        raise RuntimeError("MIF DVFS inactive")


def exercise(cycles):
    if os.stat("/var/tmp").st_dev != os.stat("/").st_dev:
        raise RuntimeError("/var/tmp must be on the root filesystem")
    status = UFS / "power/runtime_status"
    with tempfile.TemporaryFile(dir="/var/tmp") as file, mmap.mmap(-1, SIZE) as buf:
        fd = file.fileno()
        direct = os.open(f"/proc/self/fd/{fd}", os.O_RDONLY | os.O_DIRECT)
        try:
            for cycle in range(1, cycles + 1):
                data = os.urandom(SIZE)
                if os.pwrite(fd, data, 0) != SIZE:
                    raise RuntimeError("short write")
                os.fsync(fd)
                digest = hashlib.sha256(data).digest()
                deadline = time.monotonic() + 20
                while status.read_text().strip() != "suspended":
                    if time.monotonic() >= deadline:
                        raise RuntimeError("host did not enter runtime suspend")
                    time.sleep(0.05)
                start = time.monotonic()
                count = os.preadv(direct, [buf], 0)
                elapsed = time.monotonic() - start
                expect(status, "active")
                if count != SIZE or hashlib.sha256(buf).digest() != digest:
                    raise RuntimeError("direct read verification failed")
                disk_health()
                print(f"{cycle} suspended -> active, 4 MiB verified in {elapsed*1000:.1f} ms")
        finally:
            os.close(direct)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cycles", type=int, default=8)
    args = parser.parse_args()
    if not 1 <= args.cycles <= 100:
        parser.error("expected 1 to 100 cycles")
    health()
    exercise(args.cycles)
    health()
