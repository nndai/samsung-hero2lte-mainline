"""The dual boot probe must not clean orphan inodes before journal replay."""
import gzip
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    "ramdisk", Path(__file__).resolve().parents[1] / "ramdisk.py")
rd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rd)


def record(name, data):
    name = name.encode() + b"\0"
    header = b"070701" + b"".join(
        b"%08x" % field for field in
        [1, 0o100755, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(name), 0])
    return header + name + bytes(-(len(header) + len(name)) % 4) + data + bytes(-len(data) % 4)


class UfsReplay(unittest.TestCase):
    script = (b"PART_ENTRY_NAME=UBUNTU\n"
              b"mount -t ext4 -o ro,noload /dev/sda19 /ufs-root\n"
              b"mount -t ext4 -o ro,noload /dev/mmcblk0p1 /sd-root\n")

    def archive(self, script):
        return gzip.compress(record("init", b"binary") + record("debian-init", script) +
                             record("probe/blkid", b"unchanged") + record("TRAILER!!!", b""))

    def test_only_ubuntu_probe_changes(self):
        for pad in range(4):
            script = self.script + b" " * pad
            raw = gzip.decompress(rd.enable_ufs_replay(self.archive(script)))
            self.assertEqual([(r[0], r[-1]) for r in rd.records(raw)], [
                ("init", b"binary"), ("debian-init", script.replace(b",noload", b"", 1)),
                ("probe/blkid", b"unchanged"), ("TRAILER!!!", b"")])

    def test_reject_wrong_disk_or_unknown_layout(self):
        for script in (self.script.replace(b"sda19", b"sda18"), self.script * 2,
                       self.script.replace(b"UBUNTU", b"USERDATA")):
            with self.assertRaises(ValueError):
                rd.enable_ufs_replay(self.archive(script))
