"""Exercise the same SYSTEM gate as the TWRP updater, without any block device."""
import importlib.util
from pathlib import Path
import subprocess
import unittest

spec = importlib.util.spec_from_file_location(
    "evg3", Path(__file__).resolve().parents[1] / "package-evg3-guard.py")
guard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guard)


class SystemGate(unittest.TestCase):
    def run_gate(self, digest, status=0):
        stub = """
system=/dev/block/sda14
say() { :; }
abort() { exit 42; }
sha256sum() {
    [ "$1" = "$system" ] || return 1
    echo "$digest  $1"
    return "$status"
}
"""
        result = subprocess.run(
            ["sh", "-c", stub + guard.check_system() + 'echo allowed'],
            env={"digest": digest, "status": str(status)},
            text=True, capture_output=True)
        return result.returncode, result.stdout

    def test_both_verified_systems(self):
        for digest in guard.SYSTEM:
            self.assertEqual(self.run_gate(digest), (0, "allowed\n"))

    def test_mismatch_and_empty_read(self):
        for digest in ("", "0" * 64, guard.SYSTEM[1][:-1], guard.SYSTEM[0] + "0"):
            self.assertEqual(self.run_gate(digest), (42, ""))

    def test_read_error_with_valid_output(self):
        self.assertEqual(self.run_gate(guard.SYSTEM[0], 1), (42, ""))

    def test_unrecognized_recovery(self):
        with self.assertRaises(ValueError):
            guard.recovery(b"other recovery")
