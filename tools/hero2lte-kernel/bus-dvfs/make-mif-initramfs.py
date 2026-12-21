#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build a deterministic newc image containing only the RAM test."""
import gzip
from pathlib import Path
import stat
import sys

def extract(archive, name):
    data = gzip.decompress(archive.read_bytes())
    at = 0
    while data[at:at + 6] == b'070701':
        size = int(data[at + 54:at + 62], 16)
        nlen = int(data[at + 94:at + 102], 16)
        key = data[at + 110:at + 109 + nlen].decode().lstrip('./')
        pos = (at + 110 + nlen + 3) & ~3
        if key == name:
            return data[pos:pos + size]
        at = (pos + size + 3) & ~3
    raise ValueError(name)

def entry(out, name, inode, mode, data=b''):
    key = name.encode() + b'\0'
    out.extend(b'070701' + ''.join(f'{x:08x}' for x in
        (inode, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(key), 0)).encode() + key)
    out.extend(bytes(-len(out) % 4))
    out.extend(data)
    out.extend(bytes(-len(out) % 4))

def main():
    baseline, staging, output = map(Path, sys.argv[1:])
    entries = [(p, stat.S_IFDIR | 0o755, b'') for p in
               ('bin', 'dev', 'proc', 'sys', 'run', 'probe')]
    entries.append(('bin/busybox', stat.S_IFREG | 0o755, extract(baseline, 'bin/busybox')))
    for disk, dest, mode in (
        ('init-mif-ram.sh', 'init', 0o755),
        ('mif-cycle.sh', 'probe/mif-cycle.sh', 0o755),
        ('hero_bus.ko', 'probe/hero_bus.ko', 0o644),
        ('s2mps16_meter.ko', 'probe/s2mps16_meter.ko', 0o644),
        ('reboot-recovery', 'probe/reboot-recovery', 0o755),
        ('ram-bandwidth', 'probe/ram-bandwidth', 0o755),
        ('ram-retention', 'probe/ram-retention', 0o755),
    ):
        entries.append((dest, stat.S_IFREG | mode, (staging / disk).read_bytes()))
    data = bytearray()
    for i, (name, mode, payload) in enumerate(entries, 1):
        entry(data, name, i, mode, payload)
    entry(data, 'TRAILER!!!', 0, 0)
    output.write_bytes(gzip.compress(data, mtime=0))

if __name__ == '__main__':
    main()
