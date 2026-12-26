#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare native INT builds using the same RAM executable on both boots."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics
import subprocess
import time

clocks = Path('/sys/kernel/debug/clk/clk_summary')
battery = Path('/sys/class/power_supply/battery')
boot = Path('/proc/sys/kernel/random/boot_id')
dev = Path('/sys/class/devfreq/hero-int')
bus = [f'dout_top_aclk_bus{i}_528' for i in range(2)]
fsys = [f'dout_top_aclk_fsys{i}_200' for i in range(2)]
mif = [f'mout_mif{i}_mif_pll' for i in range(4)]
cpu = Path('/sys/devices/system/cpu/cpufreq')
regs = {p.read_text().strip(): p.parent / 'microvolts'
        for p in Path('/sys/class/regulator').glob('regulator.*/name')}


def read(path):
    return path.read_text().strip()


def state(rate):
    expected = {**dict.fromkeys(bus, rate), **dict.fromkeys(fsys, 200000000),
                **dict.fromkeys(mif, 3588000000)}
    actual = {row[0]: int(row[4]) for line in read(clocks).splitlines()
              if (row := line.split()) and row[0] in expected}
    uv = [int(read(regs[k])) for k in ('vdd_buck4', 'vdd_ldo8')]
    if actual != expected or uv != ([825000, 875000] if rate == 528000000 else [725000, 850000]):
        raise RuntimeError((actual, uv))
    return dict(clocks=actual, uv=uv, boot=read(boot))


def samples(binary):
    result = {}
    for core in (0, 4):
        policy = cpu / f'policy{core}'
        runs = []
        for _ in range(5):
            sample = json.loads(subprocess.check_output(
                ['taskset', '-c', str(core), str(binary)], text=True, timeout=25))
            sample['temp_mc'] = [int(read(p)) for p in sorted(
                Path('/sys/class/thermal').glob('thermal_zone*/temp'))]
            runs.append(sample)
            time.sleep(.3)
        result[core] = dict(runs=runs, governor=read(policy / 'scaling_governor'),
                            cpu_min_khz=read(policy / 'scaling_min_freq'),
                            cpu_max_khz=read(policy / 'scaling_max_freq'),
                            median={k: statistics.median(r[k] for r in runs)
                                    for k in ('read_mib_s', 'write_mib_s', 'copy_mib_s')})
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('stage', choices=('before', 'after'))
    ap.add_argument('ramtest', type=Path)
    a = ap.parse_args()
    binary = a.ramtest.resolve()
    after = a.stage == 'after'
    old, new = 528000000, 400000000
    rate = new if after else old
    result = dict(stage=a.stage, kernel=read(Path('/proc/version')),
                  binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest())
    if read(battery / 'status') not in ('Charging', 'Full'):
        raise RuntimeError('external power unavailable')
    if after:
        for _ in range(60):
            if (dev / 'cur_freq').exists() and int(read(dev / 'cur_freq')) == new:
                break
            time.sleep(1)
        if read(dev / 'governor') != 'powersave':
            raise RuntimeError('wrong governor')
    result['state'] = state(rate)
    result['ram'] = samples(binary)
    if state(rate) != result['state']:
        raise RuntimeError('hardware state changed during RAM test')
    if after:
        vote = dev / 'min_freq'
        original = int(read(vote))
        try:
            vote.write_text(str(old))
            result['raised'] = state(old)
        finally:
            vote.write_text(str(original if original > new else 0))
        result['released'] = state(new)
    with open('/dev/sda18', 'rb', buffering=0) as disk:
        data = disk.read(4096)
    if len(data) != 4096 or read(Path('/sys/class/net/wlp1s0/carrier')) != '1':
        raise RuntimeError('UFS read or Wi-Fi link failed')
    result.update(result='PASS', ufs_bytes=len(data), wifi=True)
    print(json.dumps(result))


if __name__ == '__main__':
    main()
