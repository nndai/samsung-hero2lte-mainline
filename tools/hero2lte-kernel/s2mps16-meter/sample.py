#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Record the eight BUCKs on a hero2lte, with optional short CPU controls."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import time
from statistics import mean

args = argparse.ArgumentParser()
args.add_argument('--seconds', type=int, default=45)
args.add_argument('--control', type=int, choices=[0, 4])
args = args.parse_args()
base = Path('/sys/bus/i2c/devices/2-0066/rails')
paths = {p.read_text().strip(): p.parent / 'microvolts'
         for p in Path('/sys/class/regulator').glob('regulator.*/name')}
rails = [paths[f'vdd_buck{i}'] for i in range(1, 9)]
battery = Path('/sys/class/power_supply/battery')
def stats():
    c = list(map(int, Path('/proc/stat').read_text().splitlines()[0].split()[1:9]))
    return sum(c), c[3] + c[4]

os.sched_setaffinity(0, {0, 1, 2, 3})
print(json.dumps(dict(boot=Path('/proc/sys/kernel/random/boot_id').read_text().strip(),
                      control=args.control, capacity=int((battery/'capacity').read_text()),
                      battery=(battery/'status').read_text().strip(), start=time.time())))
time.sleep(4)
work = None
samples = []
try:
    if args.control is not None:
        work = subprocess.Popen(['taskset', '-c', str(args.control), 'yes'],
                                stdout=subprocess.DEVNULL)
        time.sleep(.5)
    t0, idle0 = stats()
    start = time.monotonic()
    for i in range(args.seconds):
        time.sleep(max(0, start + i + 1 - time.monotonic()))
        data = [list(map(int, row.split())) for row in base.read_text().splitlines()]
        assert [r[0] for r in data] == list(range(1, 9))
        uv = [int(p.read_text()) for p in rails]
        mw = [v * r[2] / 1e9 for v, r in zip(uv, data)]
        samples.append((data, mw))
        print(json.dumps(dict(t=time.monotonic(), adc=data, uv=uv, mw=mw)))
    t1, idle1 = stats()
finally:
    if work:
        work.terminate()
        work.wait()
avg = [mean(mw[i] for _, mw in samples) for i in range(8)]
print(json.dumps(dict(cpu=round(100*(1-(idle1-idle0)/(t1-t0)), 2),
                      ma=[round(mean(d[i][2] for d, _ in samples)/1000, 2)
                          for i in range(8)],
                      mw=[round(v, 2) for v in avg], total_mw=round(sum(avg), 2))))
