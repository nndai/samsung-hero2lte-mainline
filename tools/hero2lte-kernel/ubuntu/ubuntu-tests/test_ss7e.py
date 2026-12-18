import io
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import device
import ss7e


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
