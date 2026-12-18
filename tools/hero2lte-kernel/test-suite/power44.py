#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Offline comparison with the imported hero2lte Samsung 4.4 DT."""
import argparse
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "drivers/power/supply/hero2lte/arch/arm64/boot/dts/exynos8890-hero2lte_battery.dtsi"
CHIP = "/soc/i2c@13650000/max77854@66"


def check(actual, expected, name):
    if actual != expected:
        raise ValueError(f"{name} got {actual}, expected {expected}")


def verify_original(donor):
    revision = "57af758d2bf2298690bfba532d461ca79d55afc9"
    base = ROOT / "drivers/power/supply/hero2lte"
    groups = {
        "drivers/battery/max77854_charger.c": (
            "max77854_set_input_current", "max77854_set_charge_current",
            "max77854_aicl_isr_work"),
        "drivers/battery/max77854_fuelgauge.c": (
            "max77854_fg_read_soc", "max77854_fg_read_rawsoc",
            "max77854_fg_get_scaled_capacity"),
        "drivers/battery/sec_battery.c": (
            "sec_bat_get_temperature_by_adc", "sec_bat_temperature_check",
            "sec_bat_swelling_check", "sec_bat_swelling_fullcharged_check"),
        "drivers/muic/universal/muic_hv_max77854.c": (
            "max77854_hv_muic_afc_control_ping", "max77854_hv_muic_detect_dev"),
    }

    def original(path):
        return subprocess.check_output(["git", "-C", str(donor), "show", f"{revision}:{path}"])

    check(SOURCE.read_bytes() == original(SOURCE.relative_to(base)), True, "donor DTSI")
    count = 0
    for path, names in groups.items():
        old = original(path)
        new = (base / path).read_bytes()
        for name in names:
            pattern = rb"^static \w+ " + name.encode() + rb"\s*\([^;{]*\)\s*\{.*?^\}"
            before = re.findall(pattern, old, re.M | re.S)
            after = re.findall(pattern, new, re.M | re.S)
            check(len(before), 1, name)
            check(before == after, True, name)
            count += 1
    print(f"PASS original battery DTSI and {count} unchanged functions from {revision[:8]}")


def verify(dtb):
    def get(node, name, fmt="u"):
        return subprocess.check_output(
            ["fdtget", "-t", fmt, str(dtb), node, name], text=True
        ).strip()

    def cells(node, name):
        return [int(x) for x in get(node, name).split()]

    text = re.sub(r"/\*.*?\*/|//[^\n]*", "", SOURCE.read_text(), flags=re.S)
    count = 0
    for node in ("battery", "max77854-fuelgauge"):
        body = text.split("\n\t" + node + " {", 1)[1].split("};", 1)[0]
        for key, value in re.findall(r"([\w,-]+,[\w_-]+)\s*=\s*<([^>]+)>;", body):
            if "&" in value:
                continue
            expected = [int(x.strip("()"), 0) & 0xffffffff for x in value.split()]
            check(cells("/" + node, key), expected, key)
            count += 1
    if count < 100:
        raise ValueError("Incomplete Samsung reference")
    for name in ("input_current_limit", "fast_charging_current",
                 "full_check_current_1st", "full_check_current_2nd"):
        check(len(cells("/battery", "battery," + name)), 40, name)
    check(get(CHIP, "compatible", "s"), "maxim,max77854", "MFD")
    check(cells(CHIP, "reg"), [0x66], "I2C")
    check(cells(CHIP, "max77854,irq-gpio")[1:], [6, 1], "IRQ")
    check(get("/muic", "muic,afcmode-tx", "bx"), "46", "AFC TX")
    args = get("/chosen", "bootargs", "s").split()
    check([x for x in args if x.startswith("pmic_info=")], ["pmic_info=35"], "USB routing")
    adc = cells("/soc/adc@13620000", "phandle")[0]
    for node in (CHIP, "/battery"):
        check(cells(node, "io-channels")[:4], [adc, 1, adc, 3], node)
        check(get(node, "io-channel-names", "s").split()[:2],
              ["adc-temp", "adc-chg-temp"], node)
    print(f"PASS {count} Samsung numeric properties, 4 cable tables, I2C, IRQ, AFC TX and ADC wiring")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("--donor", type=Path, help="Local Samsung 4.4 git repository")
    args = parser.parse_args()
    verify(args.dtb)
    if args.donor:
        verify_original(args.donor)
