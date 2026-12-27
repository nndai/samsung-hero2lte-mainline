# SPDX-License-Identifier: GPL-2.0-only
import importlib.util
from pathlib import Path
import socket
import unittest


spec = importlib.util.spec_from_file_location(
    "wifi_event_watch", Path(__file__).resolve().parents[1] / "wifi-event-watch.py",
)
watch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(watch)


class RecoveryEventTests(unittest.TestCase):
    host = b"/devices/platform/157a0000.pcie"
    endpoint = host + b"/pci0000:00/0000:00:00.0/0000:01:00.0"

    def signal(self, path, reason, sender=(0, 1), flags=0, action=b"change"):
        payload = b"\0".join((action + b"@" + path, b"ACTION=" + action,
                              b"DEVPATH=" + path, b"SS7E_PCIE_FAULT=" + reason, b""))
        return watch.recovery_event(payload, sender, flags, self.host, self.endpoint)

    def test_host_link_down(self):
        self.assertEqual(self.signal(self.host, b"link-down"), "link-down")

    def test_mailbox_fault_on_wifi_endpoint(self):
        self.assertEqual(self.signal(self.endpoint, b"mailbox"), "mailbox")

    def test_confirm_failed_read_without_waiting_for_next_idle_probe(self):
        self.assertEqual([watch.probe_delay(10, n) for n in (0, 1, 2, 0)], [10, 1, 1, 10])
        self.assertEqual(watch.probe_delay(1, 0), 1)

    def test_wrong_sources_and_events(self):
        self.assertIsNone(self.signal(self.host, b"mailbox"))
        self.assertIsNone(self.signal(self.endpoint, b"link-down"))
        self.assertIsNone(self.signal(b"/devices/another", b"mailbox"))
        self.assertIsNone(self.signal(self.host, b"link-down", sender=(123, 1)))
        self.assertIsNone(self.signal(self.host, b"link-down", flags=socket.MSG_TRUNC))
        self.assertIsNone(self.signal(self.host, b"link-down", action=b"remove"))


if __name__ == "__main__":
    unittest.main()
