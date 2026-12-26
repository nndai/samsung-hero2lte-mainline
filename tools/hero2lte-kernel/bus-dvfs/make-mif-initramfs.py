#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build a deterministic newc image containing only the RAM test."""
import gzip
import re
from pathlib import Path
import stat
import sys

def contents(archive):
    data = gzip.decompress(archive.read_bytes())
    at = 0
    while data[at:at + 6] == b'070701':
        size = int(data[at + 54:at + 62], 16)
        nlen = int(data[at + 94:at + 102], 16)
        key = data[at + 110:at + 109 + nlen].decode().lstrip('./')
        pos = (at + 110 + nlen + 3) & ~3
        if key == 'TRAILER!!!':
            break
        yield key, data[pos:pos + size]
        at = (pos + size + 3) & ~3


def extract(archive, name):
    for key, payload in contents(archive):
        if key == name:
            return payload
    raise ValueError(name)

def entry(out, name, inode, mode, data=b'', rdev=(0, 0)):
    key = name.encode() + b'\0'
    out.extend(b'070701' + ''.join(f'{x:08x}' for x in
        (inode, mode, 0, 0, 1, 0, len(data), 0, 0, *rdev, len(key), 0)).encode() + key)
    out.extend(bytes(-len(out) % 4))
    out.extend(data)
    out.extend(bytes(-len(out) % 4))

def main():
    baseline, staging, output = map(Path, sys.argv[1:4])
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
    if len(sys.argv) == 5:
        lvm = dict((name, data) for name, data in contents(Path(sys.argv[4]))
                   if re.fullmatch(r'lvm-root/(lvm|ld-linux-aarch64\.so\.1|lib[\w.+-]+)', name))
        if not {'lvm-root/lvm', 'lvm-root/ld-linux-aarch64.so.1'} <= lvm.keys():
            raise ValueError('missing Ubuntu LVM stack')
        entries.append(('lvm-root', stat.S_IFDIR | 0o755, b''))
        for name, data in sorted(lvm.items()):
            entries.append((name, stat.S_IFREG | 0o755, data))
        script = Path(__file__).with_name('mif-ubuntu.sh').read_bytes()
        entries.append(('probe/mif-ubuntu.sh', stat.S_IFREG | 0o755, script))
    data = bytearray()
    for i, (name, mode, payload) in enumerate(entries, 1):
        entry(data, name, i, mode, payload)
    entry(data, 'TRAILER!!!', 0, 0)
    output.write_bytes(gzip.compress(data, mtime=0))

if __name__ == '__main__':
    main()
