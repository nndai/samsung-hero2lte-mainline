#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the running Ubuntu MIF governor without forcing clocks or power rails."""
from pathlib import Path
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import time

PARAM = Path('/sys/module/hero_bus/parameters')
DT = Path('/sys/firmware/devicetree/base')
INT = Path('/sys/class/devfreq/hero-int')
BOOT = Path('/proc/sys/kernel/random/boot_id')
LOW = {421000, 546000, 676000}
HIGH = {845000, 1014000, 1144000, 1352000, 1539000, 1716000, 1794000}
RAILS = ('LDO11', 'BUCK6', 'LDO25', 'LDO31', 'LDO30', 'LDO34', 'LDO37')


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def read(path):
    return path.read_text().strip()


def fields(line):
    return {k: int(v) for k, v in (item.split('=') for item in line.split())}


def sample():
    # A CPU transition can land between two sysfs reads. Only compare
    # snapshots bracketed by the same hardware switch counter.
    for _ in range(10):
        before = fields(read(PARAM / 'mif_trial'))
        state = fields(read(PARAM / 'mif_auto'))
        mux = read(PARAM / 'mif_clock_sources').splitlines()
        floor = int(read(PARAM / 'mif_int_floor_khz'))
        actual = int(read(INT / 'cur_freq'))
        if before == fields(read(PARAM / 'mif_trial')):
            break
    else:
        raise RuntimeError('No coherent sample')
    rate = state['khz']
    check(not state['error'] and not before['error'] and state['active'] and not state['hold'], state)
    check(rate == before['khz'] and rate in LOW | HIGH, before)
    expected = {1794000: 400000, 1716000: 336000, 1539000: 336000}.get(rate, 255000)
    check(floor == expected and floor <= actual // 1000, (floor, actual))
    pll = int(rate in HIGH)
    statuses = '/'.join([str(1 << pll)] * 4)
    check(len(mux) == 6 and mux[1] == f'mif_pll_mux={pll} status={statuses}', mux)
    for i, row in enumerate(mux[2:]):
        source = 'mif-pll' if pll else 'bus'
        expected = f'channel={i} source={source} select={1-pll} status={2-pll} '
        check(row.startswith(expected) and row.endswith(f'pll_enabled={pll}'), row)
        if pll:
            check('pll_lock=1 ' in row, row)
    return dict(mif=rate, switches=before['switches'], int_hz=actual, floor=floor, pll=pll)


def run(directory):
    helper = Path(__file__).with_name('native-ufs-integrity.py')
    workers = []
    counts = {}
    changes = 0
    last = None
    with (directory / 'io.log').open('w+') as log:
        io = subprocess.Popen([sys.executable, str(helper), str(directory)], stdout=log)
        try:
            start = time.monotonic()
            while (elapsed := time.monotonic() - start) < 52:
                check(io.poll() is None, 'UFS worker terminated')
                if int(elapsed // 10) % 2 and not workers:
                    for _ in range(8):
                        workers.append(subprocess.Popen(['yes'], stdout=subprocess.DEVNULL))
                elif not int(elapsed // 10) % 2:
                    stop(workers)
                row = sample()
                counts[row['mif']] = counts.get(row['mif'], 0) + 1
                if last is not None and last != row['pll']:
                    changes += 1
                last = row['pll']
                print(json.dumps(dict(t=round(elapsed, 2), workers=len(workers), **row)), flush=True)
                time.sleep(0.25)
        finally:
            stop(workers)
            (directory / 'stress.stop').touch()
            try:
                io.wait(timeout=30)
            except subprocess.TimeoutExpired:
                io.kill()
                io.wait()
                raise
        log.seek(0)
        lines = log.read().splitlines()
    check(io.returncode == 0 and lines and lines[-1].startswith('UFS_PASS '), lines[-2:])
    with (directory / 'stress.bin').open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    check(digest == lines[-1].split('sha256=')[-1], 'UFS digest changed')
    print(lines[-1])
    print(json.dumps(dict(samples=counts, observed_handovers=changes)))
    check(changes >= 2 and 421000 in counts, 'Insufficient coverage of both memory sources')


def stop(workers):
    for proc in workers:
        proc.terminate()
    for proc in workers:
        proc.wait()
    workers.clear()


def main():
    check(read(Path('/etc/ss7e-lvm-root')) == 'ss7e-ufs-ubuntu-v1', 'Not Ubuntu UFS')
    check((DT / 'samsung,hero2lte-full-bus-dvfs').exists(), 'Missing full DT')
    check(read(PARAM / 'mif_bus3_trial') == 'Y', 'BUS3 disabled')
    check(read(Path('/sys/devices/system/cpu/online')) == '0-7', 'Need eight CPUs')
    check(int(read(Path('/sys/class/power_supply/battery/capacity'))) >= 20, 'Charge first')
    boot = read(BOOT)
    print('boot', boot, flush=True)
    with tempfile.TemporaryDirectory(prefix='ss7e-mif-', dir='/var/tmp') as d:
        directory = Path(d)
        check(directory.stat().st_dev == Path('/').stat().st_dev, 'Scratch must be on root UFS')
        check(shutil.disk_usage(d).free > 512 * 1024**2, 'Insufficient free space')
        run(directory)
    check(read(BOOT) == boot, 'Restarted')
    check(read(Path('/sys/class/net/wlp1s0/carrier')) == '1', 'Wi-Fi disconnected')
    journal = subprocess.check_output(['dmesg'], text=True, errors='replace')
    rails = [name for name in RAILS if re.search(fr'headless {name} .* off$', journal, re.M)]
    print('rails verified off:', ' '.join(rails))
    check(len(rails) == len(RAILS), 'Missing readback for headless rails')
    errors = re.findall(r'^.*(?:I/O error|EXT4-fs error|ufs.*(?:abort|fatal)|soft lockup|hard LOCKUP|'
                        r'Oops:|Kernel panic|hero_mif:.*(?:failed|refused)|could not disable LDO).*$',
                        journal, re.M | re.I)
    check(not errors, errors[-5:])
    print('MIF_UBUNTU_UFS_PASS')


if __name__ == '__main__':
    main()
