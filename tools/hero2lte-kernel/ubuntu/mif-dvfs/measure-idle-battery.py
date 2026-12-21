#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Measure board draw in Slate mode with the USB console still available."""
import json
from pathlib import Path
from statistics import median
from time import monotonic, sleep


SUPPLY = Path("/sys/class/power_supply")
BATTERY = SUPPLY / "battery"
MIF = Path("/sys/module/hero_bus/parameters/mif_trial")


def read(path):
    return path.read_text().strip()


def cpu():
    values = list(map(int, Path("/proc/stat").read_text().splitlines()[0].split()[1:9]))
    return sum(values), values[3] + values[4]


def main():
    slate = BATTERY / "batt_slate_mode"
    if read(slate) != "0" or int(read(BATTERY / "capacity")) < 20:
        raise RuntimeError("expected Slate off and at least 20 percent battery")
    samples = []
    rates = {}
    try:
        slate.write_text("1\n")
        sleep(8)
        start_cpu = cpu()
        start = monotonic()
        for _ in range(30):
            if any(read(SUPPLY / name / "online") != "0" for name in ("ac", "usb", "wireless")):
                raise RuntimeError("external supply still active")
            if read(BATTERY / "status") != "Discharging":
                raise RuntimeError("expected battery discharge")
            uv = int(read(BATTERY / "voltage_now"))
            ua = int(read(BATTERY / "batt_current_ua_now"))
            if ua >= 0:
                raise RuntimeError("expected negative net battery current")
            khz = int(read(MIF).split()[0].split("=")[1]) if MIF.exists() else 1794000
            rates[khz] = rates.get(khz, 0) + 1
            watts = -uv * ua / 10**12
            samples.append(watts)
            print(json.dumps({"uv": uv, "ua": ua, "w": watts, "mif_khz": khz,
                              "battery_deci_c": int(read(BATTERY / "temp"))}), flush=True)
            sleep(max(0, start + len(samples) - monotonic()))
        total, idle = cpu()
    finally:
        slate.write_text("0\n")
    print(json.dumps({"samples": len(samples), "median_w": median(samples), "min_w": min(samples),
                      "max_w": max(samples), "mif_observations": rates,
                      "cpu_percent": (1 - (idle - start_cpu[1]) / (total - start_cpu[0])) * 100,
                      "int_hz": int(read(Path("/sys/class/devfreq/hero-int/cur_freq")))}))


if __name__ == "__main__":
    main()
