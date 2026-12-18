#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Verify the hero2lte CPU idle trial build and Samsung charger DT."""
import argparse
import subprocess
from pathlib import Path

from power44 import check, verify


def get(dtb, node, prop):
    return subprocess.check_output(
        ["fdtget", "--type", "u", str(dtb), node, prop], text=True
    ).strip()


def properties(dtb, node):
    return set(subprocess.check_output(
        ["fdtget", "--properties", str(dtb), node], text=True
    ).splitlines())


def verify_idle(dtb, config, eight=False):
    required = ("CPU_IDLE", "ARM_PSCI_CPUIDLE", "GENERIC_CLOCKEVENTS_BROADCAST")
    for symbol in required:
        check(f"CONFIG_{symbol}=y" in config.read_text().splitlines(), True, symbol)

    clusters = [("apollo", 0x100, 35, 90, 750)]
    if eight:
        clusters.append(("mongoose", 0, 30, 75, 2000))
    else:
        for cpu in range(4):
            check("cpu-idle-states" in properties(dtb, f"/cpus/cpu@{cpu:x}"),
                  False, f"Mongoose core {cpu}")
    phandles = set()
    for cluster, base, enter, leave, residency in clusters:
        state = f"/cpus/idle-states/{cluster}-c2"
        for prop, value in (
            ("arm,psci-suspend-param", 0x10000),
            ("entry-latency-us", enter),
            ("exit-latency-us", leave),
            ("min-residency-us", residency),
        ):
            check(int(get(dtb, state, prop)), value, prop)
        check("local-timer-stop" in properties(dtb, state), True, "broadcast timer for C2")
        target = get(dtb, state, "phandle")
        phandles.add(target)
        for cpu in range(base, base + 4):
            node = f"/cpus/cpu@{cpu:x}"
            check(int(get(dtb, node, "reg")), cpu, node)
            check(get(dtb, node, "cpu-idle-states"), target, f"{cluster} core {cpu}")
    check(len(phandles), len(clusters), "distinct C2 states")
    verify(dtb)
    print(f"PASS Samsung C2 timing and CPU mapping for {4 * len(clusters)} cores")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("config", type=Path)
    parser.add_argument("--eight", action="store_true")
    args = parser.parse_args()
    verify_idle(args.dtb, args.config, args.eight)
