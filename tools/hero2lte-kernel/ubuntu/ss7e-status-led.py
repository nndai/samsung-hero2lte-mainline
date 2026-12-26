#!/usr/bin/env python3
"""Drive the front LED from Linux power and network events."""
import select
import signal
import socket
import time
from pathlib import Path

LEDS = Path("/sys/class/leds")
POWER = Path("/sys/class/power_supply")
WIFI = Path("/sys/class/net/wlp1s0/carrier")
COLORS = ("red", "green", "blue")


def read(path):
    try:
        return path.read_text().strip()
    except OSError:
        return ""


def show(state):
    indicators = {"ready": ("green",), "wifi": ("red", "green"), "low": ("red",), "off": ()}
    for color in COLORS:
        led = LEDS / f"{color}:status"
        (led / "trigger").write_text("none\n")
        level = {"red": 2, "green": 4, "blue": 4}[color] if color in indicators[state] else 0
        (led / "brightness").write_text(f"{level}\n")
        if color in indicators[state] and state in ("wifi", "low"):
            (led / "trigger").write_text("timer\n")
            (led / "delay_on").write_text("500\n")
            (led / "delay_off").write_text("5000\n")


def stop(*_):
    raise SystemExit


def main():
    signal.signal(signal.SIGTERM, stop)
    down_since = None
    shown = None
    with socket.socket(socket.AF_NETLINK, socket.SOCK_DGRAM, 0) as routes, \
            socket.socket(socket.AF_NETLINK, socket.SOCK_DGRAM, 15) as power:
        routes.bind((0, 1))  # RTMGRP_LINK
        power.bind((0, 1))  # Kernel device events
        try:
            while True:
                now = time.monotonic()
                if read(WIFI) == "1":
                    down_since = None
                elif down_since is None:
                    down_since = now
                capacity = read(POWER / "battery/capacity")
                low = (capacity.isdecimal() and int(capacity) <= 15 and
                       read(POWER / "battery/status") == "Discharging" and
                       all(read(POWER / name / "online") == "0" for name in ("usb", "ac")))
                wait = None if down_since is None else 60 - (now - down_since)
                offline = wait is not None and wait <= 0
                state = "low" if low else "wifi" if offline else "ready"
                if state != shown:
                    show(state)
                    shown = state
                for sock in select.select((routes, power), (), (), None if offline else wait)[0]:
                    sock.recv(65536)
        finally:
            show("off")


if __name__ == "__main__":
    main()
