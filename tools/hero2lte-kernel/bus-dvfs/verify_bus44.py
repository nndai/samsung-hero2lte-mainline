#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""One offline run for the complete SM-G935F bus change, including rollback."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def main():
    ap = argparse.ArgumentParser()
    for key in ('work', 'baseline', 'twrp', 'donor', 'firmware', 'capture', 'out'):
        ap.add_argument(key, type=Path)
    ap.add_argument('--sha256', required=True)
    opts = ap.parse_args()
    work = opts.work.resolve()
    out = opts.out.resolve()
    out.mkdir(parents=True)
    python = [sys.executable, '-B']

    def run(label, *args):
        log = out / f'{label}.log'
        print(label, flush=True)
        with log.open('w') as f:
            proc = subprocess.run(args, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT)
        if proc.returncode:
            print(log.read_text()[-1600:], file=sys.stderr)
            raise SystemExit(proc.returncode)

    run('git-diff', 'git', 'diff', '--check', 'HEAD^', 'HEAD')
    run('calibration', *python, HERE/'check_ect44.py', opts.firmware, opts.donor, opts.capture)
    for path in [HERE/'init-mif-ram.sh', HERE/'mif-cycle.sh',
                 HERE.parent/'ubuntu/mif-dvfs/mif-service.sh', HERE/'package-mif-ufs-ro.sh',
                 HERE.parent/'package.sh']:
        run(path.stem, 'bash' if path.name.startswith('package') else 'sh', '-n', path)

    build_dirs = {'ram': 'mif-bus3-ram', 'ufs-ro': 'mif-seven-ro',
                  'fixed': 'int-7.3', 'full': 'int-7.3'}
    for label, build in build_dirs.items():
        path = work/build
        if label != 'full':
            dtbs = ['power-c2'] if label != 'fixed' else ['fixed-bus', 'full-bus']
            run('build-'+label, 'make', '-s', '-j10', 'ARCH=arm64', 'LOCALVERSION=',
                'CROSS_COMPILE=aarch64-linux-gnu-', 'O='+str((path/'linux').resolve()),
                'Image', 'modules', *[f'exynos/exynos8890-hero2lte-native-{x}.dtb' for x in dtbs])
        run('package-'+label, *python, HERE/'package_bus44.py', label, path, opts.baseline,
            opts.sha256, opts.twrp, out/label, '--busybox-initrd',
            work/'mif-bus3-pms/mif-initramfs.cpio.gz')
        run('integrity-'+label, 'sha256sum', str(out/label/'expected-full.img'))
        for check in ('install', 'rollback'):
            log = (out/label/f'{check}-verify.log').read_text()
            if 'FAIL' in log or not log.strip():
                raise RuntimeError(log)
    if (out/'fixed/bundle/Image').read_bytes() != (out/'full/bundle/Image').read_bytes():
        raise RuntimeError('Control/target kernel mismatch')
    files = [p for p in out.rglob('*') if p.is_file() and not p.is_symlink()]
    manifest = ''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.relative_to(out)}\n'
                       for p in sorted(files))
    (out/'SHA256SUMS').write_text(manifest)
    print('PASS offline only. No device access.')


if __name__ == '__main__':
    main()
