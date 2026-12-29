import io
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import device
import ss7e


class DualBootTests(unittest.TestCase):
    def test_headless_suite(self):
        cases = ss7e.selected(["all"])
        self.assertIn("oled.headless", ss7e.selected(["quick"]))
        self.assertFalse({"oled.console", "oled.visual", "boot.sd"}.intersection(cases))
        self.assertFalse({"boot.sd.prepare", "boot.sd.restore"}.intersection(device.CASES))

    def test_refuse_android_root(self):
        with patch.object(device, "root_source", return_value="/dev/sda18[/ss7e-ubuntu2404]"):
            with self.assertRaises(device.TestFailure):
                device.require_ufs_write_path()

    def test_refuse_wrong_filesystem_uuid(self):
        with (patch.object(device, "require_ufs", return_value="/dev/sda19[/ss7e-ubuntu2404]"),
              patch.object(device, "out", return_value="unknown"),
              self.assertRaisesRegex(device.TestFailure, "UUID")):
            device.require_ufs_write_path()

    def test_kernel_recovery(self):
        with (patch.object(device, "wifi_state", return_value={"pci_id": "e4141544"}),
              patch.object(device, "read", side_effect=["0", "1", "host=1 ready=1 pending=0",
                                                       "1", "host=1 ready=1 pending=1"])):
            with self.assertRaises(device.TestSkip):
                device.bus_recovery(None)
            self.assertEqual(device.bus_recovery(None)["recoveries"], 1)
            with self.assertRaises(device.TestFailure):
                device.bus_recovery(None)


class ResidencyTests(unittest.TestCase):
    def measure(self, elapsed_us):
        snapshots = [[dict(time=t, usage=i, disable=0, rejected=0)]
                     for i, t in enumerate((0, elapsed_us))]
        with (patch.object(device.os, "sched_getaffinity", return_value={0, 1}, create=True),
              patch.object(device.os, "sched_setaffinity", create=True) as pin,
              patch.object(device, "c2_sample", side_effect=snapshots),
              patch.object(device.time, "sleep"),
              patch.object(device.time, "monotonic_ns", side_effect=[0, 1000000000])):
            rows = device.c2_window([None], [0], 1)
            self.assertEqual(pin.call_args_list[-1].args, (0, {0, 1}))
            return rows[0]["percent"]

    def test_on_cpu_time(self):
        self.assertEqual(self.measure(990000), 99)

    def test_reject_impossible_residency(self):
        with self.assertRaisesRegex(device.TestFailure, "invalid C2 time"):
            self.measure(1010000)


class WifiHealthTests(unittest.TestCase):
    def test_mailbox_loss_precedes_recovery_tx_timeout(self):
        log = "[  178.139335] brcmfmac 0000:01:00.0: PCIe endpoint mailbox is unavailable"
        with (patch.object(device, "out", return_value=log),
              patch.object(device, "read", return_value="trial-boot"),
              patch.object(device, "notes", [])):
            with self.assertRaisesRegex(device.TestFailure, "mailbox is unavailable"):
                device.kernel_health(None)


class UbuntuConsoleTests(unittest.TestCase):
    def test_bash_readline_escape_before_agent_ready(self):
        self.assertEqual(ss7e.serial_line(b"\x1b[?2004l\r@SS7E READY 1"), "@SS7E READY 1")

    def test_preserve_agent_json_escapes(self):
        frame = b'@SS7E+ {"message":"\\r\\n"}'
        self.assertEqual(ss7e.serial_line(frame), frame.decode())


class UsbStartupTests(unittest.TestCase):
    def test_retry_waits_for_port_then_recovers_from_blank_write_timeout(self):
        pending = Mock()
        pending.send.side_effect = OSError("Write timeout")
        ready = Mock()
        notes = []
        with (
            patch.object(ss7e, "Usb", side_effect=[FileNotFoundError("COM12"), pending, ready]),
            patch.object(ss7e.time, "sleep"),
        ):
            result = ss7e.open_ready_usb("COM12", io.BytesIO(), 10, notes)
        self.assertIs(result, ready)
        pending.ser.close.assert_called_once()
        ready.send.assert_called_once_with("")
        self.assertEqual([row["phase"] for row in notes], ["open", "blank_write"])

    def test_no_wait_preserves_first_write_failure(self):
        usb = Mock()
        usb.send.side_effect = OSError("Write timeout")
        notes = []
        with patch.object(ss7e, "Usb", return_value=usb) as opener:
            with self.assertRaisesRegex(OSError, "Write timeout"):
                ss7e.open_ready_usb("COM12", io.BytesIO(), 0, notes)
        opener.assert_called_once()
        usb.ser.close.assert_called_once()
        self.assertEqual(notes[0]["phase"], "blank_write")


class RecoveryDecisionTests(unittest.TestCase):
    def test_interrupted_probe_with_clear_watchdog_status(self):
        with tempfile.TemporaryDirectory() as directory:
            pstore = Path(directory)
            (pstore / "pmsg-ramoops-0").write_text(
                "HERO73_WDT rst_stat=0x00010000 bootstatus=0 previous-probe=1 "
                "decision=interrupted-probe\nHERO73_RAM returning to recovery\n",
                encoding="utf-8",
            )
            decisions = ss7e.recovery_decisions(pstore)
        self.assertEqual(decisions, [
            {"file": "pmsg-ramoops-0", "rst_stat": "0x00010000", "bootstatus": 0,
             "previous_probe": True, "decision": "interrupted-probe"}
        ])


if __name__ == "__main__":
    unittest.main()
