#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Measure RAM read, write and copy on each CPU cluster."""
import json
import statistics
import subprocess
from pathlib import Path


def main():
    binary = "/usr/local/lib/ss7e/mif-dvfs-trial/ram-bandwidth"
    result = {}
    for core in (0, 4):
        policy = Path(f"/sys/devices/system/cpu/cpufreq/policy{core}")
        runs = []
        for _ in range(5):
            freq = policy / "scaling_cur_freq"
            before = int(freq.read_text())
            row = json.loads(subprocess.check_output(
                ["taskset", "-c", str(core), binary], timeout=25))
            runs.append({"before_khz": before, "after_khz": int(freq.read_text()), **row})
        result[str(core)] = {
            "governor": (policy / "scaling_governor").read_text().strip(),
            "runs": runs,
            "median": {key: statistics.median(r[key] for r in runs)
                       for key in ("read_mib_s", "write_mib_s", "copy_mib_s")},
        }
    print(json.dumps(result))


if __name__ == "__main__":
    main()
