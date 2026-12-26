#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""On-device A/B/A trial of the active INT clocks with the PMIC meter loaded."""
import argparse
import json
import subprocess
import sys
from pathlib import Path

root = Path('/sys/class/devfreq/hero-int')
boot_id = Path('/proc/sys/kernel/random/boot_id')
boot = boot_id.read_text().strip()
meter = Path('/sys/bus/i2c/devices/2-0066/rails')
battery = Path('/sys/class/power_supply/battery/status')
parser = argparse.ArgumentParser()
parser.add_argument('sampler', type=Path)
parser.add_argument('--seconds', type=int, default=25)
args = parser.parse_args()


params = Path('/sys/module/hero_bus/parameters')
scaling = (params / 'scale_voltage').read_text().strip() == 'Y'


def check(rate):
    if boot_id.read_text().strip() != boot or int((root / 'cur_freq').read_text()) != rate:
        raise RuntimeError("boot ID or clock changed")
    state = (params / 'int_state').read_text().strip().splitlines()
    uv = dict(item.split('=') for item in state[0].split())
    low = scaling and rate == 400000000
    if len(state) != 30 or int(uv['int']) != (725000 if low else 825000) or int(uv['ldo8']) != (850000 if low else 875000):
        raise RuntimeError(state[0])
    if battery.read_text().strip() not in ('Charging', 'Full'):
        raise RuntimeError("external power required")


def switch(rate):
    (root / 'userspace/set_freq').write_text(str(rate))
    check(rate)


def sample(rate):
    check(rate)
    print(json.dumps(dict(boot=boot, rate=rate, scaling=scaling, state=(params / 'int_state').read_text())), flush=True)
    subprocess.run([sys.executable, '-I', str(args.sampler), '--seconds', str(args.seconds)],
                   check=True, timeout=args.seconds + 12)
    check(rate)


if __name__ == '__main__':
    if not meter.exists() or (root / 'governor').read_text().strip() != 'userspace':
        raise RuntimeError('load the PMIC meter and select the userspace governor')
    if not 1 <= args.seconds <= 120:
        parser.error('choose 1..120 samples')
    sample(528000000)
    try:
        switch(400000000)
        sample(400000000)
    finally:
        switch(528000000)
    sample(528000000)
