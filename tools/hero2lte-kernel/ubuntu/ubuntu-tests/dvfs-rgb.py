#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Sample normal DVFS decisions and verify the MAX77854 RGB channels."""

import argparse
from collections import defaultdict
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time


ROOT = Path("/sys")
DEVFREQ = ROOT / "class/devfreq/hero-int"
CPU = ROOT / "devices/system/cpu/cpufreq"
MIF = ROOT / "module/hero_bus/parameters"
LED = ROOT / "class/leds"
BOOT = Path("/proc/sys/kernel/random/boot_id")
EXT4 = ROOT / "fs/ext4/sda19/errors_count"
FAULTS = re.compile(r"EXT4-fs error|I/O error|soft lockup|hard lockup|Kernel panic|"
                    r"hero_mif:.*(?:failed|refused)|BUG:|ufs.*(?:fatal|abort)", re.I)


def read(path):
    return path.read_text().strip()


def values(path):
    return {key: int(value) for item in read(path).split()
            for key, value in (item.split("=", 1),)}


def require(condition, detail):
    if not condition:
        raise RuntimeError(detail)


def mif_snapshot():
    if not (MIF / "mif_auto").exists():
        return None
    for _ in range(12):
        before = values(MIF / "mif_trial")
        state = values(MIF / "mif_auto")
        clocks = read(MIF / "mif_clock_sources").splitlines()
        if before != values(MIF / "mif_trial"):
            continue
        require(state["khz"] == before["khz"] and not before["error"], before)
        pll = state["khz"] >= 845000
        expected = "mif_pll_mux=1 status=2/2/2/2" if pll else "mif_pll_mux=0 status=1/1/1/1"
        require(len(clocks) == 6 and clocks[1] == expected, clocks)
        source = "mif-pll" if pll else "bus"
        for channel, line in enumerate(clocks[2:]):
            require(line.startswith(f"channel={channel} source={source} ")
                    and line.endswith(f"pll_enabled={int(pll)}"), line)
            require(not pll or "pll_lock=1 " in line, line)
        state.update(switches=before["switches"], source=source)
        return state
    raise RuntimeError("MIF changed during every hardware readback")


def snapshot():
    return {
        "cpu0_khz": int(read(CPU / "policy0/scaling_cur_freq")),
        "cpu4_khz": int(read(CPU / "policy4/scaling_cur_freq")),
        "int_hz": int(read(DEVFREQ / "cur_freq")),
        "mif": mif_snapshot(),
        "thermal_mc": max(int(read(zone)) for zone in ROOT.glob("class/thermal/thermal_zone*/temp")),
    }


def rgb():
    paths = {name: LED / f"{name}:status" for name in ("red", "green", "blue")}
    original = {name: read(path / "brightness") for name, path in paths.items()}
    try:
        for name, active in paths.items():
            for path in paths.values():
                (path / "brightness").write_text("0\n")
            setting = read(active / "max_brightness")
            (active / "brightness").write_text(setting + "\n")
            time.sleep(0.15)
            readings = {color: read(path / "brightness") for color, path in paths.items()}
            require(readings == {color: setting if color == name else "0" for color in paths},
                    (name, readings))
            print(json.dumps({"rgb": name, "pmic_brightness": readings}), flush=True)
    finally:
        for name, path in paths.items():
            (path / "brightness").write_text(original[name] + "\n")
    require(all(read(path / "brightness") == original[name] for name, path in paths.items()),
            "RGB restore mismatch")


def ufs_probe():
    data = os.urandom(16 * 1024**2)
    with tempfile.TemporaryFile(dir="/var/tmp") as stream:
        require(os.fstat(stream.fileno()).st_dev == os.stat("/").st_dev,
                "Scratch file is outside Ubuntu root")
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
        os.posix_fadvise(stream.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        stream.seek(0)
        require(hashlib.file_digest(stream, "sha256").digest() == hashlib.sha256(data).digest(),
                "UFS readback differs from the source")


def stop_workers(workers):
    for worker in workers:
        worker.terminate()
    for worker in workers:
        worker.wait(timeout=5)


def exercise(expect_mif):
    require(read(EXT4) == "0", "Existing ext4 errors")
    require(all(read(CPU / f"policy{policy}/scaling_governor") == "schedutil"
                for policy in (0, 4)), "Both CPU policies must use schedutil")
    boot = read(BOOT)
    started = time.monotonic()
    counts = defaultdict(lambda: defaultdict(set))
    for phase, seconds, cpus, io in (
        ("idle", 12, 0, False), ("single", 10, 1, False),
        ("combined", 14, 6, True), ("recovery", 12, 0, False),
    ):
        with ExitStack() as cleanup:
            workers = []
            cleanup.callback(stop_workers, workers)
            for _ in range(cpus):
                workers.append(subprocess.Popen(["yes"], stdout=subprocess.DEVNULL))
            deadline = time.monotonic() + seconds
            while time.monotonic() < deadline:
                sample = snapshot()
                require(sample["thermal_mc"] < 78000, "Thermal limit reached")
                mif = sample["mif"]
                if expect_mif:
                    require(mif and mif["active"] and not (mif["error"] or mif["hold"]),
                            f"Unexpected MIF state {mif}")
                for key in ("cpu0_khz", "cpu4_khz", "int_hz"):
                    counts[phase][key].add(sample[key])
                if mif:
                    counts[phase]["mif_khz"].add(mif["khz"])
                print(json.dumps(dict(phase=phase, t=round(time.monotonic() - started, 2),
                                      **sample)), flush=True)
                if io:
                    ufs_probe()
                time.sleep(0.4)
    require(read(BOOT) == boot and read(EXT4) == "0", "Boot changed or ext4 recorded an error")
    messages = subprocess.check_output(["journalctl", "-k", "--since",
                                        f"-{int(time.monotonic() - started) + 1}s",
                                        "--no-pager"], text=True)
    require(not FAULTS.search(messages), "Kernel fault recorded during the test")
    print(json.dumps({phase: {key: sorted(v) for key, v in row.items()}
                      for phase, row in counts.items()}), flush=True)
    for domain in ("cpu0_khz", "cpu4_khz", "int_hz") + (("mif_khz",) if expect_mif else ()):
        load = counts["combined"][domain] | counts["single"][domain]
        require(min(counts["idle"][domain]) < max(load), f"{domain} did not rise")
        require(min(counts["recovery"][domain]) < max(load), f"{domain} did not fall")
    print("DVFS_RGB_PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--expect-mif", action="store_true")
    args = parser.parse_args()
    rgb()
    exercise(args.expect_mif)
