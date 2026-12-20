#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""On-device lifecycle test of the in-tree driver built as a module."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

dev = Path('/sys/class/devfreq/hero-int')
battery = Path('/sys/class/power_supply/battery')
boot = Path('/proc/sys/kernel/random/boot_id')
clocks = Path('/sys/kernel/debug/clk/clk_summary')
regs = {p.read_text().strip(): p.parent / 'microvolts'
        for p in Path('/sys/class/regulator').glob('regulator.*/name')}
boot_id = boot.read_text().strip()
bus = [f'dout_top_aclk_bus{i}_528' for i in range(2)]
fsys = [f'dout_top_aclk_fsys{i}_200' for i in range(2)]
mif = [f'mout_mif{i}_mif_pll' for i in range(4)]
high, low = 528000000, 400000000


def require(ok, context):
    if not ok:
        raise RuntimeError(context)


def read(path):
    return path.read_text().strip()


def check(label, rate, started):
    expected = {**dict.fromkeys(bus, rate), **dict.fromkeys(fsys, 200000000),
                **dict.fromkeys(mif, 3588000000)}
    actual = {row[0]: int(row[4]) for line in read(clocks).splitlines()
              if (row := line.split()) and row[0] in expected}
    uv = [int(read(regs[k])) for k in ('vdd_buck4', 'vdd_ldo8', 'vdd_buck5')]
    info = dict(phase=label, elapsed=round(time.monotonic() - started, 3),
                clocks=actual, uv=uv, boot=read(boot), charge=read(battery / 'status'))
    print(json.dumps(info), flush=True)
    require(info['boot'] == boot_id and actual == expected, info)
    require(uv == ([825000, 875000, 675000] if rate == high else
                   [725000, 850000, 675000]), uv)
    require(info['charge'] in ('Charging', 'Full'), info)
    if label not in ('before', 'unloaded'):
        require(read(dev / 'governor') == 'powersave', 'unexpected governor')
        require(int(read(dev / 'cur_freq')) == rate, label)


def measure(sampler):
    if sampler:
        subprocess.run([sys.executable, '-I', str(sampler), '--seconds', '15'],
                       check=True, timeout=25)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('module', type=Path)
    parser.add_argument('--sampler', type=Path)
    opts = parser.parse_args()
    require(not dev.exists(), 'another INT driver is active')
    check('before', high, time.monotonic())
    started = time.monotonic()
    subprocess.run(['insmod', str(opts.module.resolve())], check=True)
    try:
        check('inserted', high, started)
        measure(opts.sampler)
        time.sleep(max(0, started + 38 - time.monotonic()))
        check('hold', high, started)
        while int(read(dev / 'cur_freq')) != low and time.monotonic() - started < 46:
            time.sleep(.2)
        check('release', low, started)
        measure(opts.sampler)
        for request, target in [(high, high), (0, low)]:
            (dev / 'min_freq').write_text(str(request))
            check(f'vote-{request}', target, started)
        require(Path('/sys/class/net/wlp1s0/carrier').read_text().strip() == '1',
                'Wi-Fi lost')
        with open('/dev/sda18', 'rb', buffering=0) as disk:
            require(len(disk.read(4096)) == 4096, 'short UFS read')
    finally:
        subprocess.run(['rmmod', 'hero_int'], check=True)
    check('unloaded', high, started)
    measure(opts.sampler)
    print(json.dumps(dict(result='PASS', boot=read(boot))), flush=True)


if __name__ == '__main__':
    main()
