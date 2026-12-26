#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Forward relevant systemd state changes to the kernel LED module."""
from pathlib import Path

import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

UNITS = (
    "systemd-networkd.service",
    "ss7e-wifi.service",
    "ss7e-mif-dvfs.service",
    "ss7e-monitor.socket",
    "ss7e-monitor.service",
    "ss7e-monitor-usb.socket",
    "ss7e-monitor-usb.service",
)
SYSTEMD = "org.freedesktop.systemd1"
MANAGER = "/org/freedesktop/systemd1"
FAULT = Path("/sys/module/ss7e_status_led/parameters/systemd_failed")


def unit_path(name):
    encoded = "".join(c if c.isalnum() else f"_{ord(c):02x}" for c in name)
    return f"{MANAGER}/unit/{encoded}"


def main():
    DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus(private=True)
    manager = dbus.Interface(bus.get_object(SYSTEMD, MANAGER), SYSTEMD + ".Manager")
    watched = {unit_path(name) for name in UNITS}
    previous = None

    def report():
        nonlocal previous
        units = manager.ListUnitsByNames(UNITS, timeout=3)
        fault = any(active == "failed" for _, _, _, active, *_ in units)
        if fault != previous:
            FAULT.write_text(f"{int(fault)}\n")
            previous = fault

    def on_properties(interface, changed, invalidated):
        if "ActiveState" in changed or "ActiveState" in invalidated:
            report()

    def on_unit(name, path):
        if path in watched:
            report()

    for path in watched:
        bus.add_signal_receiver(
            on_properties, signal_name="PropertiesChanged", path=path,
            arg0=SYSTEMD + ".Unit", bus_name=SYSTEMD,
            dbus_interface="org.freedesktop.DBus.Properties",
        )
    for signal in ("UnitNew", "UnitRemoved"):
        bus.add_signal_receiver(
            on_unit, signal_name=signal, path=MANAGER,
            bus_name=SYSTEMD, dbus_interface=SYSTEMD + ".Manager",
        )
    manager.Subscribe(timeout=3)
    report()
    GLib.MainLoop().run()


if __name__ == "__main__":
    main()
