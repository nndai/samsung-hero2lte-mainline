#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Control the S7 edge OLED without suspending the system."""
import argparse
import fcntl
import os
from pathlib import Path
import selectors
import signal
import struct
import time

TIOCLINUX = 0x541C
UNBLANK = 4
BLANK = 14
BLANKED = 15
PANEL = Path("/sys/bus/platform/drivers/hero2lte-panel/13960000.panel-handoff/panel_idle")
PIPELINE = PANEL.with_name("pipeline_idle")
ULPS = PANEL.with_name("dsim_ulps")
TIMEOUT = 60
INPUT_EVENT = struct.Struct("@llHHi")


def power_device():
    for name in Path("/sys/class/input").glob("event*/device/name"):
        if name.read_text().strip() == "gpio-keys":
            return Path("/dev/input") / name.parents[1].name
    raise RuntimeError("gpio-keys is missing")


def scanout(blank):
    # The first black frame must reach the panel before TE is masked.
    if blank:
        time.sleep(.15)
    try:
        PANEL.write_text("1\n" if blank else "0\n")
    except FileNotFoundError:
        pass  # Plain simplefb on kernels without the optional module.
    except OSError as exc:
        print(f"DECON state change failed: {exc}", flush=True)
        if not blank:
            raise


def terminate(_sig, _frame):
    raise SystemExit()


def headless():
    signal.signal(signal.SIGTERM, terminate)
    with open("/dev/tty0", "rb", buffering=0) as console:
        was_blank = bool(fcntl.ioctl(console, TIOCLINUX, bytearray([BLANKED])))
        if not was_blank:
            fcntl.ioctl(console, TIOCLINUX, bytes([BLANK]))
            time.sleep(.15)
        try:
            PIPELINE.write_text("1\n")
            if PIPELINE.read_text().strip() != "1 0":
                raise RuntimeError("DECON hardware did not stop")
            if ULPS.read_text().strip() != "1 15":
                raise RuntimeError("DSIM lanes did not enter ULPS")
            print("OLED blank, DECON stopped and DSIM in ULPS", flush=True)
            while True:
                signal.pause()
        finally:
            PIPELINE.write_text("0\n")
            if not was_blank:
                fcntl.ioctl(console, TIOCLINUX, bytes([UNBLANK]))
                scanout(False)
            else:
                PANEL.write_text("1\n")


def run():
    signal.signal(signal.SIGTERM, terminate)
    with (open("/dev/tty0", "rb", buffering=0) as console,
          open(power_device(), "rb", buffering=0) as power,
          open("/dev/kmsg", "rb", buffering=0) as kmsg,
          selectors.DefaultSelector() as poll):
        blank = bool(fcntl.ioctl(console, TIOCLINUX, bytearray([BLANKED])))
        os.lseek(kmsg.fileno(), 0, os.SEEK_END)
        poll.register(power, selectors.EVENT_READ)
        deadline = time.monotonic() + TIMEOUT
        try:
            if blank:
                PIPELINE.write_text("1\n")
            else:
                PIPELINE.write_text("0\n")
                scanout(False)
                poll.register(kmsg, selectors.EVENT_READ)
            while True:
                timeout = None if blank else max(0, deadline - time.monotonic())
                for key, _ in poll.select(timeout):
                    if key.fileobj is power:
                        events = power.read(INPUT_EVENT.size * 16)
                        if any(event[2:] == (1, 116, 1)
                               for event in INPUT_EVENT.iter_unpack(events)):
                            if blank:
                                PIPELINE.write_text("0\n")
                                fcntl.ioctl(console, TIOCLINUX, bytes([UNBLANK]))
                                scanout(False)
                                os.lseek(kmsg.fileno(), 0, os.SEEK_END)
                                poll.register(kmsg, selectors.EVENT_READ)
                                blank = False
                                print("OLED on: power key", flush=True)
                            deadline = time.monotonic() + TIMEOUT
                    else:
                        try:
                            message = kmsg.read(8192)
                        except BrokenPipeError:
                            continue
                        priority = int(message.split(b",", 1)[0]) & 7
                        if not blank and priority < int(Path("/proc/sys/kernel/printk").read_text().split()[0]):
                            deadline = time.monotonic() + TIMEOUT
                if not blank and time.monotonic() >= deadline:
                    blank = True
                    fcntl.ioctl(console, TIOCLINUX, bytes([BLANK]))
                    time.sleep(.15)
                    PIPELINE.write_text("1\n")
                    poll.unregister(kmsg)
                    print("OLED off: DECON stopped and DSIM in ULPS", flush=True)
        finally:
            PIPELINE.write_text("0\n")
            if blank:
                fcntl.ioctl(console, TIOCLINUX, bytes([UNBLANK]))
            scanout(False)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()
    if args.headless:
        headless()
    else:
        run()
