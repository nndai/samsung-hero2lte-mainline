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


def fixture(full, floor=421):
    rows = []
    descent = LEVELS[:LEVELS.index(floor) + 1]
    rates = descent + descent[-2:2:-1]
    if full:
        rates += (1539, 1716, 1794, 421, 1716, 1716, 1716, 1794, 421, 1794)
    for i, mhz in enumerate(rates):
        count = i if i <= 18 else (27, 35, 35, 35, 36, 45, 54)[i - 19]
        state = (f'khz={mhz}000 switches={count} armed={int(i > 0)} '
                 f'complete={int(i in (18, 25))} error=0')
        if i >= 19:
            a53 = 1586000 if i in (20, 21) else 442000
            m1 = {21: 1976000, 22: 1976000, 23: 2080000}.get(i, 728000)
            rows.append(f'MIF_AUTO active={int(i != 25)} hold=0 a53={a53} m1={m1} '
                        f'floor=421000 target={mhz}000 khz={mhz}000 error=0')
        rows.append('MIF_RETENTION_OK')
        floor = {1794: 400, 1716: 336, 1539: 336, 1352: 255, 1144: 255}.get(mhz, 200)
        rows.append(f'MIF_SOURCE {state} int_khz={floor * 1000 if i else 0}')
        bus = int(mhz in BUS)
        rows.append(f'top_bus_sel={bus * 3} bus3_pll_hz={BUS.get(mhz, 1872000000)}')
        if mhz == 676:
            rows.append('con0=a09c0320 lock=450 expected_lock=450 pms_flags_match=1')
        for ch in range(4):
            source = 'bus' if bus else 'mif-pll'
            rows.append(f'channel={ch} source={source} select={bus} status={bus + 1} '
                        f'pll_lock={1 - bus} pll_enabled={1 - bus}')
        dvs = '81' if i < 3 or mhz == 1794 else '89'
        vth = '04' if i >= 16 and mhz >= 1539 else '00'
        rows.append(f'id=02 buck1_ctrl=d8 buck1_vsel={VSEL[mhz]:02x} buck7_vsel=80 '
                    f'ldo9=50 dvs={dvs} asv_dvs=88 selmif=ff vth={vth} buck1_ramp=1')
        uv = 300000 + VSEL[mhz] * 6250
        rows.extend([f'mif_power {state} current_ua=100000 voltage_uv={uv} '
                     f'power_mw={uv / 10000:.3f}'] * 8)
        if i == 18:
            rows.append('MIF_HOLD active=1 hold=1 a53=442000 m1=728000 '
                        'floor=421000 target=1794000 khz=1794000 error=0')
    if not full:
        rows.append('MIF_LOWER_ONLY_END=1352')
    rows.append('MIF_RAM_TEST=PASS')
    return '\n'.join(rows).encode()


class MifCapture(unittest.TestCase):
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
