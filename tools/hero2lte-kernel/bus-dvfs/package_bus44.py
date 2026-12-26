#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Offline package builder. Never opens a USB, ADB or network connection to a phone."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'tools/hero2lte-ram/support'))
from boot_format import BOOT_LIMIT, boot_prefix, parse_boot  # noqa: E402


def check(ok, message):
    if not ok:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def output(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def run(*args, cwd=ROOT):
    subprocess.run(args, cwd=cwd, check=True)


def stage_module(build, out):
    service = HERE.parent / 'ubuntu/mif-dvfs'
    bundle = out / 'mif-dvfs'
    bundle.mkdir()
    run('make', '-s', '-C', build, f'M={HERE}', 'modules')
    module = bundle / 'hero_bus.ko'
    shutil.copyfile(HERE / module.name, module)
    check(output('modinfo', '-F', 'vermagic', module).split()[0] == '7.3.0-hero2lte',
          'Unexpected module vermagic')
    for param in ('mif_bus3_trial', 'mif_reboot_421', 'mif_pll_trial'):
        check(param + ':' in output('modinfo', '-F', 'parmtype', module), param)
    check(b'int_all_levels\0' in module.read_bytes(), 'Missing INT audit')
    shutil.copyfile(service / 'mif-service.sh', bundle / 'mif-service.sh')
    (out/'ss7e-mif-bus3').write_text('hero2lte-421-1794\n')
    shutil.copyfile(service / 'ss7e-mif-dvfs.service', out / 'ss7e-mif-dvfs.service')
    (bundle/'SHA256SUMS').write_text(''.join(
        f'{sha(p.read_bytes())}  {p.name}\n' for p in sorted(bundle.iterdir())))
    run('sha256sum', '-c', 'SHA256SUMS', cwd=bundle)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('profile', choices=('ram', 'ufs-ro', 'fixed', 'full'))
    ap.add_argument('build', type=Path, help='Directory with linux/ and shim-upstream/')
    ap.add_argument('baseline', type=Path)
    ap.add_argument('hash')
    ap.add_argument('twrp', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--busybox-initrd', type=Path)
    args = ap.parse_args()
    out, profile = args.out.resolve(), args.profile
    build = (args.build/'linux').resolve(strict=True)
    before = args.baseline.read_bytes()
    check(sha(before) == args.hash and len(before) == BOOT_LIMIT, 'BOOT mismatch')
    original = parse_boot(boot_prefix(before))
    rev = output('git', 'rev-parse', 'HEAD')
    check(not output('git', 'status', '--porcelain', '--untracked-files=no'), 'Dirty sources')
    check((build/'source').resolve() == ROOT, 'Unexpected kernel source')
    check((build/'include/config/kernel.release').read_text().strip() == '7.3.0-hero2lte',
          'Unexpected kernel release')
    os.environ['PATH'] = '/usr/sbin:' + os.environ['PATH']
    os.environ.update(ARCH='arm64', CROSS_COMPILE='aarch64-linux-gnu-', LOCALVERSION='',
                      TWRP_IMAGE=str(args.twrp.resolve(strict=True)), HERO_FULL_BUS='1')
    out.mkdir(parents=True)
    (out/'linux').symlink_to(build, target_is_directory=True)
    shutil.copytree(args.build/'shim-upstream', out/'shim-upstream')
    shutil.copyfile(build/'.config', out/'kernel.config')
    (out/'source-commit').write_text(rev+'\n')
    if profile in ('ram', 'ufs-ro'):
        check(args.busybox_initrd is not None, 'Need static BusyBox')
        run('bash', HERE/'package-mif-ufs-ro.sh', *(['--ram-only'] if profile == 'ram' else []),
            out, args.baseline, args.hash, args.busybox_initrd)
    else:
        dt = 'exynos8890-hero2lte-native-' + profile + '-bus.dtb'
        (out/'runtime-dtb').write_text(dt+'\n')
        initrd = out/'initramfs.cpio.gz'
        initrd.write_bytes(original.ramdisk)
        if profile == 'full':
            stage_module(build, out)
        run('bash', HERE.parent/'package.sh', out, args.baseline, args.hash, initrd, 'G935FXXU8ETI2')
    boot = (out/'boot-native.img').read_bytes()
    check(len(boot) <= BOOT_LIMIT, 'Image too large')
    candidate = parse_boot(boot)
    check(candidate.dtb == original.dtb, 'Outer Samsung DTBH changed')
    if profile in ('fixed', 'full'):
        check(candidate.ramdisk == original.ramdisk, 'Ubuntu ramdisk changed')
    check((out/'expected-full.img').read_bytes() == boot + before[len(boot):], 'BOOT tail')
    props = set(output('fdtget', '-p', out/'bundle/shim.dtb', '/').splitlines())
    for key, enabled in [('full-bus-dvfs', True), ('bus-boot-only', profile == 'fixed'),
                         ('mif-auto-ubuntu', profile == 'full'),
                         ('mif-ram-test', profile == 'ram'), ('mif-ufs-ro-test', profile == 'ufs-ro')]:
        check((f'samsung,hero2lte-{key}' in props) == enabled, f'{profile}: {key}')
    (out/'baseline-sha256').write_text(args.hash+'\n')
    manifest = ''.join(f'{sha(p.read_bytes())}  {p.name}\n' for p in sorted(out.glob('*.zip')))
    check(len(manifest.splitlines()) == 2, 'Expected exactly two ZIPs')
    (out/'SHA256SUMS').write_text(manifest)
    print(profile, 'BOOT bytes', len(boot), 'source', rev, 'DTBH', sha(candidate.dtb))
    print(manifest)


if __name__ == '__main__':
    main()
