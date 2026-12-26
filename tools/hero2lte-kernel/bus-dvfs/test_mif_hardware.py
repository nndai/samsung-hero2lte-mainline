#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check real 1794 MHz timing and rehearse CPU limits for 1716 MHz."""
import json
from pathlib import Path
import subprocess
import time

params = Path('/sys/module/hero_bus/parameters')
m1 = Path('/sys/devices/system/cpu/cpufreq/policy4')
boot = Path('/proc/sys/kernel/random/boot_id')


def require(ok, info):
    if not ok:
        raise RuntimeError(info)


def read(path):
    return path.read_text().strip()


def fields(line):
    return dict(part.split('=') for part in line.split())


def floors():
    return {int(cpu): int(mif) for cluster, cpu, mif in
            (line.split() for line in read(params / 'minlock').splitlines()) if cluster == '1'}


def wait_limit(path, expected):
    for _ in range(100):
        if int(read(path)) == expected:
            return
        time.sleep(.02)
    raise RuntimeError(f'{path.name} expected {expected}, read {read(path)}')


def rehearsal():
    table = floors()
    require(table[1976000] <= 1716000 < table[2080000], table)
    prior = int(read(m1 / 'scaling_max_freq'))
    require(prior >= 1976000, prior)
    cap = m1 / 'scaling_max_freq'
    try:
        cap.write_text('1976000')
        wait_limit(cap, 1976000)
        seen = []
        frequencies = tuple(map(int, read(m1 / 'scaling_available_frequencies').split()))
        before = int(fields(read(params / 'mif_votes').splitlines()[0])['big_up'])
        with subprocess.Popen(['taskset', '-c', '4', 'yes'],
                              stdout=subprocess.DEVNULL) as load:
            try:
                for _ in range(32):
                    actual = int(read(m1 / 'scaling_cur_freq'))
                    require(actual in frequencies and actual <= 1976000, actual)
                    require(table.get(actual, 0) <= 1716000, actual)
                    seen.append(actual)
                    time.sleep(.025)
            finally:
                load.terminate()
        after = int(fields(read(params / 'mif_votes').splitlines()[0])['big_up'])
        require(after > before and max(seen) >= 1560000, seen)
        status = read(params / 'mif_cpu_interlock')
        require(status in ('held=1 live=0', 'held=0 live=0 unavailable=1'), status)
        return dict(max_khz=max(seen), increases=after - before, interlock=fields(status))
    finally:
        cap.write_text(str(prior))
        wait_limit(cap, prior)


def clocks():
    selected = {f'fout_mif{i}_pll' for i in range(4)}
    result = {cols[0]: int(cols[4])
              for line in Path('/sys/kernel/debug/clk/clk_summary').read_text().splitlines()
              if (cols := line.split()) and cols[0] in selected}
    require(set(result) == selected and set(result.values()) == {3588000000}, result)
    return result


def main():
    before = read(boot)
    pll = clocks()
    rows = [fields(line) for line in read(params / 'mif_calibration').splitlines()]
    cfg, opp, volt = rows[:3]
    channels = rows[-4:]
    require(cfg['offset_valid'] == '1' and cfg['write_vref'] == '0', cfg)
    require(opp['asv_1794_uv'] == opp['asv_1716_uv'] == volt['buck1_uv'] == '925000', (opp, volt))
    require(volt['replay_down'] == volt['replay_up'] == '0', volt)
    require([int(row['channel']) for row in channels] == list(range(4)), channels)
    require(all(r['mask'] == '3ff' and r['timing'] == opp['timing_1794']
                and r['pll_round_hz'] == '3432000000' for r in channels), channels)
    require({(r['mr14'], r['mr22']) for r in (rows[3], rows[4], rows[15])} == {('17', '26')}, rows)
    cpu = rehearsal()
    require(read(boot) == before and clocks() == pll, 'live MIF or boot changed')
    print(json.dumps(dict(result='PASS', boot=before, clocks=pll, cpu=cpu,
                          calibration=cfg, voltage=volt, timing=opp, channels=channels)))


if __name__ == '__main__':
    main()
