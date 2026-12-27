#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Recover only hero2lte Wi-Fi, following kernel events with a fallback probe."""

import os
from pathlib import Path
import select
import socket
import time

HOST = "157a0000.pcie"
DRIVER = Path("/sys/bus/platform/drivers/exynos8890-wifi-pcie")
ENDPOINT = Path("/sys/bus/pci/devices/0000:01:00.0")
PCI_ID = bytes.fromhex("e4141544")


def device_path(path):
    return "/" + path.resolve(strict=True).relative_to("/sys").as_posix()


def recovery_event(data, sender, flags, host_path, endpoint_path):
    if sender[0] != 0 or flags & socket.MSG_TRUNC:
        return None
    fields = dict(item.split(b"=", 1) for item in data.split(b"\0")[1:] if b"=" in item)
    if fields.get(b"ACTION") != b"change":
        return None
    path = fields.get(b"DEVPATH")
    reason = fields.get(b"SS7E_PCIE_FAULT")
    if reason == b"link-down" and path == host_path:
        return "link-down"
    if reason == b"mailbox" and path == endpoint_path:
        return "mailbox"
    return None


def config_id():
    try:
        with (ENDPOINT / "config").open("rb", buffering=0) as stream:
            return stream.read(4)
    except OSError:
        return b""


def recover():
    (DRIVER / "unbind").write_text(HOST + "\n")
    (DRIVER / "bind").write_text(HOST + "\n")
    ident = b""
    for _ in range(10):
        ident = config_id()
        if ident == PCI_ID:
            break
        time.sleep(1)
    print(f"PCIe Wi-Fi config after recovery: {ident.hex() or 'unavailable'}", flush=True)


def probe_delay(interval, failures):
    # Confirm an all-ones read promptly even with a long idle interval.
    return 1 if failures else interval


def main():
    idle = Path("/sys/firmware/devicetree/base/samsung,hero2lte-wifi-powersave")
    interval = float(os.environ.get("SS7E_WIFI_FALLBACK_SEC", "10" if idle.exists() else "1"))
    if not 1 <= interval <= 60:
        raise ValueError("Fallback interval must be between 1 and 60 seconds")
    with socket.socket(socket.AF_NETLINK, socket.SOCK_DGRAM, 15) as events:
        events.bind((0, 1))  # NETLINK_KOBJECT_UEVENT, raw kernel multicast group
        host_path = device_path(DRIVER / HOST).encode()
        endpoint_path = device_path(ENDPOINT).encode()
        if not endpoint_path.startswith(host_path + b"/"):
            raise RuntimeError("Wrong Wi-Fi PCIe topology")
        if ((ENDPOINT / "vendor").read_text().strip(), (ENDPOINT / "device").read_text().strip()) != (
            "0x14e4", "0x4415"
        ):
            raise RuntimeError("Wrong Wi-Fi endpoint")
        attempts = failures = 0
        probe_at = time.monotonic() + interval
        ready_at = 0
        print("Wi-Fi PCIe event listener ready", flush=True)
        while attempts < 3:
            ready, _, _ = select.select([events], [], [], max(0, probe_at - time.monotonic()))
            reason = None
            if ready:
                try:
                    data, _, flags, sender = events.recvmsg(8192)
                    reason = recovery_event(data, sender, flags, host_path, endpoint_path)
                except OSError as error:
                    print(f"PCIe uevent receive failed: {error}", flush=True)
            now = time.monotonic()
            if now >= probe_at:
                if not (DRIVER / HOST).is_symlink():
                    raise RuntimeError("PCIe Wi-Fi host is unbound")
                failures = failures + 1 if config_id() == b"\xff" * 4 else 0
                probe_at = now + probe_delay(interval, failures)
                if failures >= 3 and reason is None:
                    reason = "config-fallback"
            if reason is None or now < ready_at:
                continue
            attempts += 1
            print(f"PCIe Wi-Fi recovery {attempts}/3 due to {reason}", flush=True)
            recover()
            failures = 0
            ready_at = time.monotonic() + 15
            probe_at = ready_at + interval
        print("PCIe Wi-Fi recovery attempt limit reached", flush=True)


if __name__ == "__main__":
    main()
