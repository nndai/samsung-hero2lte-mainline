#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Verify the hero2lte A53-only idle trial build and Samsung charger DT."""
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


def verify_idle(dtb, config):
    required = ("CPU_IDLE", "ARM_PSCI_CPUIDLE", "GENERIC_CLOCKEVENTS_BROADCAST")
    for symbol in required:
        check(f"CONFIG_{symbol}=y" in config.read_text().splitlines(), True, symbol)

    state = "/cpus/idle-states/apollo-c2"
    for prop, value in (
        ("arm,psci-suspend-param", 0x10000),
        ("entry-latency-us", 35),
        ("exit-latency-us", 90),
        ("min-residency-us", 750),
    ):
        check(int(get(dtb, state, prop)), value, prop)
    check("local-timer-stop" in properties(dtb, state), True, "broadcast timer for C2")

    target = get(dtb, state, "phandle")
    for cpu in range(4):
        check(get(dtb, f"/cpus/cpu@{0x100 + cpu:x}", "cpu-idle-states"),
              target, f"A53 core {cpu}")
        check("cpu-idle-states" in properties(dtb, f"/cpus/cpu@{cpu:x}"),
              False, f"Mongoose core {cpu}")
    verify(dtb)
    print("PASS vendor A53 C2 parameters, four A53 references, and no Mongoose C2")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("config", type=Path)
    args = parser.parse_args()
    verify_idle(args.dtb, args.config)
