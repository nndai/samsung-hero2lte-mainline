#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate the full Samsung INT/MIF tables with hero_bus inspect_only=1."""
import itertools
import json
from pathlib import Path
import sys
import unittest

PARAMS = Path('/sys/module/hero_bus/parameters')
CLOCKS = Path('/sys/kernel/debug/clk/clk_summary')
BOOT = Path('/proc/sys/kernel/random/boot_id')
INT_KHZ = (690000, 680000, 670000, 660000, 650000, 640000, 630000, 620000,
           610000, 600000, 468000, 400000, 336000, 255000, 200000, 168000, 127000)
MIF_KHZ = (1794000, 1716000, 1539000, 1352000, 1144000, 1014000, 845000,
           676000, 546000, 421000, 286000, 208000)
BUS = tuple(f'dout_top_aclk_bus{i}_528' for i in range(2))
FSYS = tuple(f'dout_top_aclk_fsys{i}_200' for i in range(2))
MIF = tuple(f'mout_mif{i}_mif_pll' for i in range(4))
PLL = tuple(f'mout_top_sclk_bus{i}_pll' for i in range(4))
# Offset within the ECT mux/divider arrays.
TRACKED = {BUS[0]: 0, BUS[1]: 1, FSYS[0]: 12, FSYS[1]: 13}
KEYS = BUS + FSYS + MIF + PLL + ('oscclk',)


def read(name):
    return (PARAMS / name).read_text().strip()


def clocks():
    return {cols[0]: int(cols[4])
            for line in CLOCKS.read_text().splitlines()
            if (cols := line.split()) and cols[0] in KEYS}


def divide(rate, divider):
    return (rate + divider) // (divider + 1)


def transition(old, new, rates):
    # Samsung pwrcal-dfs.c executes TRANS_HIGH, TRANS_DIFF and TRANS_LOW.
    m0, d0 = old
    m1, d1 = new
    safe = max(divide(rates[m0], d0), divide(rates[m1], d1))
    intermediate = max(d0, d1)
    return (divide(rates[m0], intermediate) <= safe and
            divide(rates[m1], intermediate) <= safe)


def fields(line):
    return dict(pair.split('=') for pair in line.split())


class LevelTests(unittest.TestCase):
    result = {}

    @classmethod
    def setUpClass(cls):
        if read('inspect_only') != 'Y':
            raise RuntimeError('load hero_bus with inspect_only=1')
        cls.before = clocks()
        cls.boot = BOOT.read_text().strip()
        if set(cls.before) != set(KEYS):
            raise RuntimeError(f'missing clocks: {set(KEYS) - set(cls.before)}')

    @unittest.skipUnless((PARAMS / 'int_all_levels').exists(), "INT audit is separate")
    def test_int_all_levels(self):
        levels = []
        for i, line in enumerate(read('int_all_levels').splitlines()):
            khz, enabled, uv, mfc, *members = line.split()
            self.assertEqual(int(khz), INT_KHZ[i])
            self.assertIn(int(enabled), (0, 1))
            self.assertEqual(len(members), 29)
            self.assertEqual(int(mfc), 598000 if i < 10 else 0)
            self.assertTrue(all(len(pair) == 2 for pair in members))
            pairs = [tuple(int(x, 16) for x in pair) for pair in members]
            levels.append(dict(khz=int(khz), enabled=int(enabled), uv=int(uv),
                               pairs=pairs, clocks={}))
        self.assertEqual(len(levels), len(INT_KHZ))
        count = 0
        for name, index in TRACKED.items():
            names = PLL if name in BUS else (*PLL[:2], 'oscclk')
            rates = [self.before[p] for p in names]
            for lev in levels:
                mux, divider = lev['pairs'][index]
                self.assertLess(mux, len(rates))
                self.assertLessEqual(divider, 15)
                lev['clocks'][name] = divide(rates[mux], divider)
            for src, dst in itertools.permutations(levels, 2):
                self.assertTrue(transition(src['pairs'][index], dst['pairs'][index], rates),
                                (src['khz'], dst['khz'], name))
                count += 1
        self.assertEqual(count, 17 * 16 * 4)
        self.assertEqual(levels[0]['clocks'][BUS[0]], 528000000)
        self.assertEqual(levels[10]['clocks'][BUS[0]], 400000000)
        self.assertEqual(levels[10]['clocks'][FSYS[0]], 200000000)
        expected = {
            690000: 528000000, 468000: 400000000, 400000: 400000000,
            255000: 264000000, 200000: 200000000,
        }
        for lev in levels:
            hz = lev['clocks'][BUS[0]]
            if lev['khz'] in expected:
                self.assertEqual(hz, expected[lev['khz']])
            lev['passes_mif_1794_floor'] = lev['khz'] >= 400000
            lev['keeps_fsys_at_200'] = all(lev['clocks'][clk] == 200000000 for clk in FSYS)
            lev['live_validated'] = lev['khz'] in (690000, 468000)
        self.result.update(int_levels=levels, int_pair_checks=count,
                           int_tracked_clocks=list(TRACKED))

    def test_cpu_floors(self):
        by_cluster = [{}, {}]
        for line in read('minlock').splitlines():
            cluster, cpu, mif = map(int, line.split())
            self.assertNotIn(cpu, by_cluster[cluster])
            self.assertIn(mif, MIF_KHZ)
            by_cluster[cluster][cpu] = mif
        rates = []
        for cpu in (0, 4):
            path = Path(f'/sys/devices/system/cpu/cpufreq/policy{cpu}/scaling_available_frequencies')
            rates.append(list(map(int, path.read_text().split())))
        self.assertEqual([len(x) for x in rates], [12, 16])
        total = 0
        for little, big in itertools.product(*rates):
            floor = max(421000, by_cluster[0].get(little, 0), by_cluster[1].get(big, 0))
            self.assertIn(floor, MIF_KHZ[:-2])
            if big >= 2080000:
                self.assertEqual(floor, 1794000)
            total += 1
        self.result.update(cpu_pairs=total)

    def test_mif_all_levels(self):
        lines = read('mif_all_levels').splitlines()
        self.assertEqual(len(lines), len(MIF_KHZ))
        status = fields(lines[-1])
        self.assertEqual(status, dict(simulated='264', busy='blocked', live='0',
                                      training='synthetic', donor_mr14_fallback='MR22'))
        asv = [int(x) for x in read('voltage_table').splitlines()[2].split()[1:]]
        self.assertEqual(len(asv), len(MIF_KHZ))
        modes = []
        for i, line in enumerate(lines[:-1], 1):
            khz, units, values = line.split(' ', 2)
            v = {k: int(x) for k, x in fields(values).items()}
            self.assertEqual((int(khz), units), (MIF_KHZ[i], 'kHz'))
            self.assertEqual(v['row'], 12 if int(khz) >= 845000 else 13)
            self.assertEqual(v['uv'], asv[i] or 875000)
            self.assertGreater(v['writes'], 0)
            self.assertGreater(v['clocks'], 0)
            modes.append(dict(khz=int(khz), voltage_source='asv' if asv[i] else '4.4-dts-model',
                              below_4_4_floor=int(khz) < 421000, **v))
        self.result.update(mif_replay=status, mif_levels=modes, mif_start_khz=MIF_KHZ[0])

    @classmethod
    def tearDownClass(cls):
        if clocks() != cls.before or BOOT.read_text().strip() != cls.boot:
            raise RuntimeError('live clock snapshot or boot ID changed')
        cls.result.update(boot=cls.boot, stable_clocks=cls.before)


if __name__ == '__main__':
    result = unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(LevelTests))
    if not result.wasSuccessful():
        sys.exit(1)
    print(json.dumps(dict(result='PASS', **LevelTests.result)))
