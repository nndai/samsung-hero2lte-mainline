#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read-only SM-G935F MIF regression. Use with hero_bus loaded."""
import collections
import itertools
import json
import re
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
    return dict(boot=Path('/proc/sys/kernel/random/boot_id').read_text().strip(),
                pll=clocks, interconnect=(params / 'int_state').read_text())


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


def main():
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
    require(before == state(), 'live clock or voltage changed')
    print(json.dumps(dict(boot=before['boot'], pll=before['pll'], floor_pairs=floors,
                          replay=report, plan=plan, voltages=volts, result='PASS')))


if __name__ == '__main__':
    main()
