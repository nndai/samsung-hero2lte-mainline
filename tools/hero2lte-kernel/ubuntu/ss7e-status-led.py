#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Report Ubuntu status on the Galaxy S7 edge front RGB LED."""

import json
from pathlib import Path
import signal
import subprocess

LEDS = Path("/sys/class/leds")
COLORS = ("red", "green", "blue")
BATTERY = Path("/sys/class/power_supply/battery/capacity")
WIFI = Path("/sys/class/net/wlp1s0/carrier")
EXT4 = Path("/sys/fs/ext4/sda18/errors_count")
UNITS = (
    "systemd-networkd.service",
    "ss7e-wifi.service",
    "ss7e-mif-dvfs.service",
    "ss7e-monitor.socket",
    "ss7e-monitor.service",
    "ss7e-monitor-usb.socket",
    "ss7e-monitor-usb.service",
)
# On/off times in milliseconds. A zero off time means steady.
PATTERNS = {
    "fault": ("red", 200, 200),
    "low": ("red", 0, 0),
    "online": ("green", 2500, 500),
    "ready": ("blue", 0, 0),
    "off": (None, 0, 0),
}


def read(path):
    try:
        return path.read_text().strip()
    except OSError:
        return ""


def unit_states():
    output = subprocess.check_output(
        ["systemctl", "show", "--property=Id,ActiveState,SubState", *UNITS],
        text=True, timeout=4,
    )
    return {row["Id"]: row for block in output.strip().split("\n\n")
            if (row := dict(line.split("=", 1) for line in block.splitlines()))}


def has_wifi_ip():
    if read(WIFI) != "1":
        return False
    result = subprocess.run(
        ["ip", "-j", "-4", "address", "show", "dev", "wlp1s0", "scope", "global"],
        capture_output=True, text=True, timeout=4,
    )
    return result.returncode == 0 and any(
        entry.get("addr_info") for entry in json.loads(result.stdout)
    )


def choose_state(fault, capacity, wifi_ip, listening):
    if fault:
        return "fault"
    if capacity.isdecimal() and int(capacity) < 20:
        return "low"
    return "online" if wifi_ip and listening else "ready"


def status():
    units = unit_states()
    errors = read(EXT4)
    fault = (errors.isdecimal() and int(errors) > 0) or any(
        unit["ActiveState"] == "failed" for unit in units.values()
    )
    listener = units.get("ss7e-monitor.socket", {})
    listening = (listener.get("ActiveState") == "active"
                 and listener.get("SubState") in ("listening", "running"))
    return choose_state(fault, read(BATTERY), has_wifi_ip(), listening)


def show(state):
    selected, delay_on, delay_off = PATTERNS[state]
    for color in COLORS:
        led = LEDS / f"{color}:status"
        (led / "trigger").write_text("none\n")
        (led / "brightness").write_text("0\n")
    if selected is None:
        return
    led = LEDS / f"{selected}:status"
    (led / "brightness").write_text(read(led / "max_brightness") + "\n")
    if delay_off:
        (led / "trigger").write_text("timer\n")
        (led / "delay_on").write_text(f"{delay_on}\n")
        (led / "delay_off").write_text(f"{delay_off}\n")


def main():
    from threading import Event

    stopped = Event()
    signal.signal(signal.SIGTERM, lambda *_: stopped.set())
    previous = None
    try:
        while not stopped.is_set():
            try:
                state = status()
            except (subprocess.SubprocessError, ValueError):
                state = "fault"
            if state != previous:
                show(state)
                previous = state
            if state == "low":
                red = LEDS / "red:status"
                for delay, value in ((0.25, "0"), (0.25, read(red / "max_brightness")),
                                     (0.25, "0")):
                    if stopped.wait(delay):
                        return
                    (red / "brightness").write_text(value + "\n")
                stopped.wait(2.5)
                previous = None
            else:
                stopped.wait(3)
    finally:
        show("off")


if __name__ == "__main__":
    main()
