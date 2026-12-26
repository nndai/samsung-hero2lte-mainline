#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Write, flush and direct-read a bounded scratch file during MIF changes."""
import argparse
import hashlib
import mmap
import os
import time
from pathlib import Path

BLOCK = 1 << 20
SLOTS = 128


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--interval", type=float, default=0.22,
                        help="minimum seconds between writes")
    args = parser.parse_args()
    directory = args.directory.resolve(strict=True)
    sample = directory / "stress.bin"
    fd = os.open(sample, os.O_CREAT | os.O_EXCL | os.O_RDWR | os.O_DIRECT, 0o600)
    hashes = [None] * SLOTS
    started = time.monotonic()
    count = 0
    try:
        with mmap.mmap(-1, BLOCK) as data:
            while not (directory / "stress.stop").exists():
                slot = count % SLOTS
                offset = slot * BLOCK
                data[:] = os.urandom(BLOCK)
                expected = hashlib.sha256(data).hexdigest()
                begin = time.monotonic()
                if os.pwritev(fd, [data], offset) != BLOCK:
                    raise OSError("short direct write")
                os.fdatasync(fd)
                if (os.preadv(fd, [data], offset) != BLOCK or
                        hashlib.sha256(data).hexdigest() != expected):
                    raise OSError(f"data mismatch at slot {slot}")
                hashes[slot] = expected
                count += 1
                print(f"UFS_IO {count} {begin:.6f} {time.monotonic():.6f} {expected}", flush=True)
                time.sleep(max(0, begin + args.interval - time.monotonic()))
            if count < SLOTS:
                raise RuntimeError("insufficient samples to fill scratch file")
            for slot, expected in enumerate(hashes):
                if (os.preadv(fd, [data], slot * BLOCK) != BLOCK or
                        hashlib.sha256(data).hexdigest() != expected):
                    raise OSError(f"final data mismatch at slot {slot}")
    finally:
        os.close(fd)
    with sample.open("rb") as source:
        digest = hashlib.file_digest(source, "sha256").hexdigest()
    print(f"UFS_PASS count={count} elapsed={time.monotonic()-started:.3f} sha256={digest}",
          flush=True)


if __name__ == "__main__":
    main()
