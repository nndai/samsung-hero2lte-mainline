#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package the instrumented donor in a BOOT-only RAM image and verify both ZIPs."""

import argparse
import gzip
from importlib import import_module
from pathlib import Path
import stat
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
SUPPORT = HERE.parents[1] / 'hero2lte-ram/support'
sys.path.insert(0, str(SUPPORT))
from boot_format import BOOT_LIMIT, BOOTLOADER_DTBH, Boot, boot_prefix, parse_boot, replace_kernel
from package import installer, sha

CPIO = import_module('make-mif-initramfs')
BOOTLOADER = 'G935FXXU8ETI2'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('build', 'baseline', 'vendor_boot', 'busybox_initrd', 'twrp', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--sha256', required=True, help='Known full BOOT baseline hash')
    args = parser.parse_args()
    base = args.baseline.read_bytes()
    if len(base) != BOOT_LIMIT or sha(base) != args.sha256:
        raise ValueError('Unexpected BOOT baseline')
    if sha(parse_boot(boot_prefix(base)).dtb) != BOOTLOADER_DTBH[BOOTLOADER]:
        raise ValueError('Unexpected rollback board table')
    # 4.4 needs the vendor DT bindings, including the Samsung chipid node.
    # The exact TWRP image is the reference that booted on this board.
    recovery = args.twrp.read_bytes()
    if recovery[:8] != b'ANDROID!':
        raise ValueError('Unexpected recovery header')
    sizes = struct.unpack_from('<10I', recovery, 8)
    page, length = sizes[7:9]
    if page != 2048 or sizes[4] or not length:
        raise ValueError('Unexpected recovery section layout')
    start = page + sum((sizes[i] + page - 1) // page * page for i in (0, 2, 4))
    dtbh = recovery[start:start + length]
    if dtbh[:4] != b'DTBH' or sha(dtbh) != (
            '44fee8d8eb8f721ca35dc4f28ba979f074c89850e8c1c24ae9b3297352be19bc'):
        raise ValueError('Unexpected Samsung recovery DTBH')
    vendor = parse_boot(args.vendor_boot.read_bytes())
    cfg = set((args.build / '.config').read_text().splitlines())
    required = {'CONFIG_USB_CONFIGFS_ACM=y', 'CONFIG_DEVTMPFS=y', 'CONFIG_BLK_DEV_INITRD=y'}
    if not required <= cfg:
        raise ValueError('Kernel configuration lacks the RAM probe interfaces')

    args.out.mkdir(parents=True)
    probe = args.out / 'test-vth44'
    subprocess.run(['aarch64-linux-gnu-gcc', '-O2', '-Wall', '-Wextra', '-static',
                    str(HERE / 'test-vth44.c'), '-o', str(probe)], check=True)
    reboot = args.out / 'reboot-recovery'
    subprocess.run(['aarch64-linux-gnu-gcc', '-O2', '-Wall', '-Wextra', '-static',
                    str(HERE / 'reboot-recovery.c'), '-o', str(reboot)], check=True)
    busybox = args.out / 'busybox'
    busybox.write_bytes(CPIO.extract(args.busybox_initrd, 'bin/busybox'))
    busybox.chmod(0o755)
    applets = set(subprocess.check_output(['qemu-aarch64-static', str(busybox), '--list'],
                                          text=True).splitlines())
    required_applets = {'blockdev', 'cat', 'dmesg', 'grep', 'hostname', 'ln', 'mkdir',
                        'mount', 'sh', 'sleep', 'touch', 'uname'}
    if not required_applets <= applets:
        raise ValueError('Missing BusyBox applets: ' + ', '.join(sorted(required_applets - applets)))
    entries = [(name, stat.S_IFDIR | 0o755, b'') for name in ('bin', 'dev', 'proc', 'sys', 'probe')]
    entries += [(name, stat.S_IFREG | 0o755, data) for name, data in (
        ('init', (HERE / 'init-samsung44-pscdc.sh').read_bytes()),
        ('bin/busybox', busybox.read_bytes()),
        ('probe/test-vth44', probe.read_bytes()),
        ('probe/run-comparison.sh', (HERE / 'run-samsung44-pscdc.sh').read_bytes()),
        ('probe/reboot-recovery', reboot.read_bytes()),
    )]
    # Install the aliases while packaging: BusyBox --install depends on /proc/self/exe.
    entries += [(f'bin/{name}', stat.S_IFLNK | 0o777, b'busybox')
                for name in sorted(required_applets)]
    cpio = bytearray()
    for inode, (name, mode, payload) in enumerate(entries, 1):
        CPIO.entry(cpio, name, inode, mode, payload)
    CPIO.entry(cpio, 'dev/console', len(entries) + 1, stat.S_IFCHR | 0o600, rdev=(5, 1))
    CPIO.entry(cpio, 'dev/kmsg', len(entries) + 2, stat.S_IFCHR | 0o600, rdev=(1, 11))
    CPIO.entry(cpio, 'TRAILER!!!', 0, 0)
    ramdisk = gzip.compress(cpio, mtime=0)

    header = bytearray(vendor.header)
    struct.pack_into('<I', header, 16, len(ramdisk))
    struct.pack_into('<I', header, 40, len(dtbh))
    kernel = (args.build / 'arch/arm64/boot/Image').read_bytes()
    image = replace_kernel(Boot(bytes(header), vendor.kernel, ramdisk, dtbh, vendor.page), kernel)
    candidate = parse_boot(image)
    if (candidate.kernel, candidate.ramdisk, candidate.dtb) != (kernel, ramdisk, dtbh):
        raise ValueError('BOOT round-trip changed a section')
    after = image + base[len(image):]
    if len(after) != BOOT_LIMIT:
        raise ValueError('BOOT exceeds partition capacity')

    installed = args.out / 'expected-full.img'
    installed.write_bytes(after)
    (args.out / 'baseline-sha256').write_text(sha(base) + '\n')
    for name, original, before, payload, logfile in (
        ('hero2lte-native-BOOT-only', args.baseline, base, image, 'install-verify.log'),
        ('rollback-BOOT-only', installed, after, base, 'rollback-verify.log'),
    ):
        installer(args.out, name, before, payload, bootloader=BOOTLOADER)
        with (args.out / logfile).open('x') as log:
            subprocess.run([sys.executable, str(SUPPORT / 'test-installer.py'), str(args.twrp),
                            str(original), str(args.out / (name + '.zip')), '--bootloader',
                            BOOTLOADER], check=True, stdout=log)
    print('Verified install and rollback, full BOOT SHA-256', sha(after))


if __name__ == '__main__':
    main()
