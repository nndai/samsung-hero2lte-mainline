#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host-only tests for the serial verifier. Fixtures do not access hardware."""
from pathlib import Path
import runpy
import unittest
from unittest.mock import Mock, patch


capture = runpy.run_path(str(Path(__file__).with_name('capture-mif-serial.py')))
verify = capture['verify_capture']
LEVELS = (1794, 1716, 1539, 1352, 1144, 1014, 845, 676, 546, 421)
VSEL = dict(zip(LEVELS, (100, 100, 96, 90, 77, 71, 68, 60, 60, 48)))
BUS = {676: 1352000000, 546: 1092000000, 421: 841750000}


def fixture(full, floor=421, trial=False, echo=False):
    rows = []
    descent = LEVELS[:LEVELS.index(floor) + 1]
    rates = descent + descent[-2:2:-1]
    manual = 2 * (len(descent) - 1)
    if full:
        votes = (1716, 1716, 1716) if floor == 845 else (1014, 1539, 1539)
        rates += (1539, 1716, 1794, floor, *votes, 1794, floor, 1794)
    up = down = 0
    for i, mhz in enumerate(rates):
        step = i - manual
        auto_counts = (18, 23, 23, 23, 24, 30, 36) if floor == 845 else (27, 31, 34, 34, 36, 45, 54)
        count = i if step <= 0 else auto_counts[step - 1]
        state = (f'khz={mhz}000 switches={count} armed={int(i > 0)} '
                 f'complete={int(step in (0, 7))} error=0')
        if step > 0:
            a53 = 1586000 if step in (2, 3) else 442000
            m1 = {3: 1976000, 4: 1976000, 5: 2080000}.get(step, 728000)
            rows.append(f'MIF_AUTO active={int(step != 7)} hold=0 a53={a53} m1={m1} '
                        f'floor=421000 target={mhz}000 khz={mhz}000 error=0')
        rows.append('MIF_RETENTION_OK')
        vote = {1794: 400, 1716: 336, 1539: 336, 1352: 255, 1144: 255}.get(mhz, 200)
        rows.append(f'MIF_SOURCE {state} int_khz={vote * 1000 if i else 0}')
        bus = int(mhz in BUS)
        rows.append(f'top_bus_sel={bus * 3} bus3_pll_hz={BUS.get(mhz, 1872000000)}')
        if mhz == 676:
            rows.append('con0=a09c0320 lock=450 expected_lock=450 pms_flags_match=1')
        for ch in range(4):
            source = 'bus' if bus else 'mif-pll'
            rows.append(f'channel={ch} source={source} select={bus} status={bus + 1} '
                        f'pll_lock={1 - bus} pll_enabled={1 - bus}')
        dvs = '81' if i < 3 or mhz == 1794 else '89'
        vth = '04' if i >= manual - 2 and mhz >= 1539 else '00'
        if trial:
            dvs = '8e'
            if i and rates[i-1] >= 1539 > mhz:
                down += 1
                rows.append('hero_mif: Vth requested=00 readback=00 checks=1 changed=1')
            if i and rates[i-1] < 1539 <= mhz:
                up += 1
                result = '04 checks=1' if echo else '00 checks=6'
                rows.append(f'hero_mif: Vth requested=04 readback={result} changed=1')
            no_echo = int(not echo and up > 0 and up == down)
            vth = vth if echo else '00'
            rows.append(f'MIF_VTH trial=1 up={up} down={down} '
                        f'unconfirmed={0 if echo else up} no_echo={no_echo}')
        rows.append(f'id=02 buck1_ctrl=d8 buck1_vsel={VSEL[mhz]:02x} buck7_vsel=80 '
                    f'ldo9=d6 dvs={dvs} asv_dvs=88 selmif=ff vth={vth} buck1_ramp=1')
        uv = 300000 + VSEL[mhz] * 6250
        rows.extend([f'mif_power {state} current_ua=100000 voltage_uv={uv} '
                     f'power_mw={uv / 10000:.3f}'] * 8)
        if i == manual:
            rows.append('MIF_HOLD active=1 hold=1 a53=442000 m1=728000 '
                        'floor=421000 target=1794000 khz=1794000 error=0')
    if not full:
        rows.append('MIF_LOWER_ONLY_END=1352')
    rows.append('MIF_RAM_TEST=PASS')
    return '\n'.join(rows).encode()


class MifCapture(unittest.TestCase):
    def test_shared_pll_mux_readback_in_both_directions(self):
        baseline = fixture(False).decode().splitlines()
        rows = []
        for line in baseline:
            rows.append(line)
            if line.startswith('top_bus_sel='):
                bus = line.startswith('top_bus_sel=3 ')
                rows.append('mif_pll_mux=0 status=1/1/1/1' if bus else
                            'mif_pll_mux=1 status=2/2/2/2')
        data = '\n'.join(rows).encode()
        self.assertEqual(len(verify(data, 'lower', False, require_pll_mux=True)),
                         len(capture['PROFILES']['lower']))
        invalid_logs = (
            '\n'.join(baseline).encode(),
            data.replace(b'mif_pll_mux=0 status=1/1/1/1', b'mif_pll_mux=0 status=1/1/1/2', 1),
            data.replace(b'mif_pll_mux=1 status=2/2/2/2\n', b'', 1),
        )
        for invalid in invalid_logs:
            with self.assertRaisesRegex(RuntimeError, 'MIF PLL mux'):
                verify(invalid, 'lower', False, require_pll_mux=True)

    def test_combined_bus_sweep(self):
        opps = [690, 680, 670, 660, 650, 640, 630, 620, 610, 600, 468, 400, 336, 255, 200]
        bus = [528] * 3 + [468] * 2 + [400] * 7 + [336, 264, 200]
        rows = ['INT_OPPS ' + ' '.join(str(i * 1000000) for i in reversed(opps))]
        sweep = [f'INT_OK id={o} bus0={b}' for o, b in zip(opps, bus)]
        rows += sweep + sweep[-2::-1]
        for rate in (421, 1014, 1539, 1539, 1794, 421, 1794):
            vote = {421: 200000, 1014: 200000, 1539: 336000, 1794: 400000}[rate]
            rows.append(f'INT_AUTO mif={rate} floor={vote} actual={vote * 1000}')
        rows += ['MIF_VTH trial=1 up=3 down=3 unconfirmed=3 no_echo=1',
                 'INT_MIF_FULL_SWEEP=PASS', 'MIF_RAM_TEST=PASS']
        data = fixture(True, trial=True).replace(b'MIF_RAM_TEST=PASS', '\n'.join(rows).encode())
        self.assertEqual(len(verify(data, 'auto-full', False)), 26)
        for old in (b'khz=1014000 switches=31', b'khz=1539000 switches=34',
                    b'INT_OK id=680 bus0=528', b'INT_OPPS ', b'INT_MIF_FULL_SWEEP=PASS',
                    b'INT_AUTO mif=421', b'up=3 down=3', b'INT_OK id=255 bus0=264'):
            with self.assertRaises(RuntimeError):
                verify(data.replace(old, b'bad', 1), 'auto-full', False)

    def test_native_ufs_checks_every_phase(self):
        rates = capture['PROFILES']['auto-pll']
        markers = [f'MIF_UFS_RW_OK {rate if i else "baseline"} {"a" * 64}'.encode()
                   for i, rate in enumerate(rates)]
        data = fixture(True, 845, True).replace(b'int_khz=200000', b'int_khz=255000')
        data += b'\n' + b'\n'.join(markers) + b'\nMIF_UFS_RW_TEST=PASS\n'
        self.assertEqual(len(verify(data, 'auto-pll', False)), len(rates))
        for invalid in (data.replace(markers[2], b'MIF_UFS_RW_OK 999 a'),
                        data.replace(markers[-1], b'MIF_UFS_RW_OK 1794 ' + b'b' * 64)):
            with self.assertRaises(RuntimeError):
                verify(invalid, 'auto-pll', False)

    def test_ufs_samples_match_baseline(self):
        rates = (1794, 845)
        lines = [f'MIF_UFS_SHA256 {stage} {part} {offset} {"a" * 64}'
                 for stage in ('baseline', '845')
                 for part in ('sda14', 'sda18') for offset in (0, 50, 96)]
        check = capture['verify_ufs_hashes']
        check(lines, rates)
        with self.assertRaises(RuntimeError):
            check(lines[:-1], rates)
        lines[-1] = lines[-1][:-1] + 'b'
        with self.assertRaises(RuntimeError):
            check(lines, rates)

    def test_pll_auto_requires_sweep_and_vth_commands(self):
        for echo in (True, False):
            data = fixture(True, 845, True, echo)
            self.assertEqual(len(verify(data, 'auto-pll', False)), 20)
            for before, after in ((b'up=3', b'up=2'), (b'ldo9=d6', b'ldo9=d5'),
                                  (b'switches=36', b'switches=35'), (b'changed=1', b'changed=2'),
                                  (b'khz=845000', b'khz=676000'), (b'vth=00', b'vth=ff')):
                with self.subTest(marker=before), self.assertRaises(RuntimeError):
                    self.assertIn(before, data)
                    verify(data.replace(before, after, 1), 'auto-pll', False)
            with self.assertRaises(RuntimeError):
                verify(data, 'auto-pll', True)
        with self.assertRaises(RuntimeError):
            verify(fixture(True, 845, True), 'pll', False)

    def test_no_echo_needs_paired_write_and_independent_asv(self):
        data = fixture(True, 845, True)
        down = b'00 readback=00 checks=1 changed=1'
        first, rest = data.split(down, 1)
        with self.assertRaises(RuntimeError):
            verify(first + down + rest.replace(down, down[:-1] + b'0', 1), 'auto-pll', False)
        wrong = data.replace(b'buck1_vsel=44', b'buck1_vsel=45')
        with self.assertRaises(RuntimeError):
            verify(wrong.replace(b'725000', b'731250'), 'auto-pll', False)

    @patch('time.sleep')
    def test_int_boot_release_before_mif(self, sleep):
        boot = b'~ # cat /sys/class/devfreq/hero-int/cur_freq\r\n528000000\r\nMIF_INT_END\r\n'
        ready = boot.replace(b'528000000', b'400000000')
        port = Mock()
        capture['wait_int_ready'](port, Mock(side_effect=[boot, ready]), 2)
        self.assertEqual(port.write.call_count, 2)
        sleep.assert_called_once_with(2)
        for bad in (boot, b'', ready + boot, b'0\n', b'I/O error\n'):
            with self.assertRaises(RuntimeError):
                capture['wait_int_ready'](port, Mock(return_value=bad), 1)

    def test_isolate_first_bus3_handoff(self):
        pll = fixture(False, 845)
        bus = fixture(False, 676)
        for data, profile, count, minimum in (
                (pll, 'low-pll', 10, 845), (bus, 'bus3-entry', 12, 676)):
            rates = [rate for rate, _ in verify(data, profile, False)]
            self.assertEqual((len(rates), min(rates), rates[-1]), (count, minimum, 1352))
            with self.assertRaises(RuntimeError):
                verify(data.replace(b'END=1352', b'END=1539'), profile, False)
        with self.assertRaises(RuntimeError):
            verify(pll, 'bus3-entry', False)
        for before, after in ((b'a09c0320', b'a09c0300'), (b'lock=450', b'lock=600'),
                              (b'pms_flags_match=1', b'pms_flags_match=0')):
            with self.assertRaises(RuntimeError):
                verify(bus.replace(before, after, 1), 'bus3-entry', False)

    def test_initial_unused_bus_parent(self):
        data = fixture(False)
        boot = data.replace(b'top_bus_sel=0', b'top_bus_sel=2', 1)
        self.assertEqual(len(verify(boot, 'lower', False)), 16)
        with self.assertRaises(RuntimeError):
            verify(boot.replace(b'top_bus_sel=0', b'top_bus_sel=2', 1), 'lower', False)

    def test_lower_stops_before_crossing(self):
        data = fixture(False)
        phases = verify(data, 'lower', False)
        self.assertEqual((len(phases), phases[-1][0]), (16, 1352))
        with self.assertRaises(RuntimeError):
            verify(data, 'bus3', False)

    def test_full_qualifies_before_automatic(self):
        data = fixture(True)
        self.assertEqual(len(verify(data, 'auto-full', False)), 26)
        with self.assertRaises(RuntimeError):
            verify(data, 'auto-full', True)

    def test_reject_corrupt_observations(self):
        data = fixture(True)
        for before, after in (
            (b'vth=04', b'vth=00'), (b'dvs=89 ', b'dvs=81 '),
            (b'buck7_vsel=80', b'buck7_vsel=81'), (b'voltage_uv=925000', b'voltage_uv=900000'),
            (b'switches=54', b'switches=53'), (b'MIF_RETENTION_OK', b'MIF_RETENTION_LOST'),
            (b'bus3_pll_hz=841750000', b'bus3_pll_hz=842000000'),
        ):
            with self.subTest(marker=before):
                self.assertIn(before, data)
                with self.assertRaises(RuntimeError):
                    verify(data.replace(before, after, 1), 'auto-full', False)


if __name__ == '__main__':
    unittest.main()
