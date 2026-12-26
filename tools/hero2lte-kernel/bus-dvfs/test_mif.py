#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read-only SM-G935F MIF regression. Use with hero_bus loaded."""
import argparse
import collections
import errno
import itertools
import json
import os
import re
import time
from pathlib import Path

params = Path('/sys/module/hero_bus/parameters')
cpu = Path('/sys/devices/system/cpu/cpufreq')
opps = (1794000, 1716000, 1539000, 1352000, 1144000,
        1014000, 845000, 676000, 546000, 421000)


def require(ok, context):
    if not ok:
        raise RuntimeError(context)


def state():
    clocks = {}
    for line in Path('/sys/kernel/debug/clk/clk_summary').read_text().splitlines():
        cols = line.split()
        if cols and re.fullmatch('mout_mif[0-3]_mif_pll', cols[0]):
            clocks[cols[0]] = int(cols[4])
    require(len(clocks) == 4 and set(clocks.values()) == {3588000000}, clocks)
    try:
        interconnect = (params / 'int_state').read_text()
    except OSError as exc:
        if exc.errno != errno.ENODEV:
            raise
        # The inspect-only module leaves INT to the built-in provider.
        interconnect = Path('/sys/class/devfreq/hero-int/cur_freq').read_text().strip()
        require(interconnect in ('400000000', '528000000'), interconnect)
    return dict(boot=Path('/proc/sys/kernel/random/boot_id').read_text().strip(),
                pll=clocks, interconnect=interconnect)


def minlocks():
    freq = [list(map(int, (cpu / f'policy{i}/scaling_available_frequencies')
                     .read_text().split())) for i in (0, 4)]
    require([len(x) for x in freq] == [12, 16], freq)
    locks = [{}, {}]
    for line in (params / 'minlock').read_text().splitlines():
        cluster, rate, floor = map(int, line.split())
        require(floor in opps and rate not in locks[cluster], line)
        locks[cluster][rate] = floor
    # Only the lowest two boot OPPs (one per cluster) have no ECT row.
    for group, rates in zip(locks, freq):
        require(set(rates).difference(group) == {min(rates)}, group)
    histogram = collections.Counter()
    for little, big in itertools.product(*freq):
        floor = max(421000, locks[0].get(little, 0), locks[1].get(big, 0))
        require(floor in opps, floor)
        if big >= 2080000:
            require(floor == 1794000, (little, big, floor))
        histogram[floor] += 1
    require(sum(histogram.values()) == 192 and min(histogram) == 421000, histogram)
    return histogram


def fields(line):
    return dict(pair.split('=') for pair in line.split())


def snapshot():
    lines = (params / 'mif_votes').read_text().splitlines()
    counts = {k: int(v) for k, v in fields(lines[0]).items()}
    dwell = {int(k): int(v) for k, v in (line.split() for line in lines[1:])}
    require(counts['invalid'] == 0 and set(dwell) == set(opps), counts)
    require(sum(dwell.values()) == counts['ns'], dwell)
    return counts, dwell


def delta(a, b):
    counters = {k: b[0][k] - v for k, v in a[0].items()}
    times = {k: b[1][k] - v for k, v in a[1].items()}
    require(min(times.values()) >= 0 and sum(times.values()) == counters['ns'], times)
    return dict(counters=counters, floor_ms={k: round(v / 1e6, 2) for k, v in times.items()})


def observe(seconds):
    start = snapshot()
    time.sleep(seconds)
    idle = snapshot()
    original = os.sched_getaffinity(0)
    try:
        for core in (0, 4):
            os.sched_setaffinity(0, {core})
            end = time.monotonic() + 0.4
            while time.monotonic() < end:
                sum(range(10000))
            time.sleep(.5)
    finally:
        os.sched_setaffinity(0, original)
    trial = delta(idle, snapshot())
    for key in ('little_up', 'little_down', 'big_up', 'big_down', 'changes'):
        require(trial['counters'][key] > 0, trial)
    return dict(idle=delta(start, idle), bursts=trial)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--observe', type=int, default=0,
                        help='observe CPU floors for 1..120 s then briefly exercise each cluster')
    opts = parser.parse_args()
    require(0 <= opts.observe <= 120, opts.observe)
    before = state()
    floors = minlocks()
    report = (params / 'mif_replay').read_text().splitlines()
    plan = (params / 'plan').read_text().splitlines()
    require(len(plan) == 9 and len(report) == 10, report)
    require(fields(report[-1]) == dict(simulated='180', busy='blocked', live='0',
                                       training='synthetic', donor_mr14_fallback='MR22'), report)
    volts = (params / 'voltage_table').read_text().splitlines()
    require(volts[0] == 'version=8 error=0', volts)
    mif = list(map(int, volts[2].split()[1:]))
    for i, (row, description) in enumerate(zip(report, plan), 1):
        rate, units, body = row.split(maxsplit=2)
        p, r = fields(description), fields(body)
        dst = opps[i]
        high = dst >= 845000
        require(units == 'kHz' and int(rate) == int(p['target']) == dst, row)
        require(int(p['hop']) == (936000 if high else 528000), description)
        require(int(p['vth_down']) == (dst < 1539000), description)
        require(int(r['row']) == (12 if high else 13), row)
        require(p['dmc'] == f"{r['row']},{i}", description)
        require(int(r['uv']) == mif[i] and int(r['clocks']) > 0 and int(r['writes']) > 0, row)
        switch = 0 if dst > 962000 else mif[0]
        if dst <= 468000:
            switch = mif[8] + 56250
        require(int(r['switch_uv']) == switch, row)
    votes = observe(opts.observe) if opts.observe else None
    require(before == state(), 'live clock or voltage changed')
    print(json.dumps(dict(boot=before['boot'], pll=before['pll'], floor_pairs=floors, votes=votes,
                          replay=report, plan=plan, voltages=volts, result='PASS')))


if __name__ == '__main__':
    main()
