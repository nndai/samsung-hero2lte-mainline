# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the native MIF validator without touching sysfs or the block device."""
from pathlib import Path
import runpy
import unittest
from unittest.mock import patch


bus = runpy.run_path(str(Path(__file__).with_name('test-native-bus.py')))


class NativeProfile(unittest.TestCase):
    def test_native_root_checks(self):
        for disk, label in [('sda18', 'USERDATA'), ('sda19', 'UBUNTU')]:
            for observed, errors, resets, valid in [
                    (label, 0, 0, True), ('SYSTEM', 0, 0, False),
                    (label, 1, 0, False), (label, 0, 1, False)]:
                with self.subTest(disk=disk, label=observed, errors=errors, resets=resets):
                    root = f'/dev/{disk}[/ss7e-ubuntu2404] ext4'
                    values = {'ss7e-root-id': 'ss7e-ubuntu2404-v1', 'errors_count': str(errors),
                              'stats': f'Host Resets: {resets}\nPM Resume errors: 0'}
                    fn = bus['check_root']
                    with patch('subprocess.check_output', side_effect=[root, observed]), \
                            patch.dict(fn.__globals__, read=lambda p: values[p.name]):
                        if valid:
                            fn()
                        else:
                            with self.assertRaises(RuntimeError):
                                fn()

    def test_floor_and_source(self):
        for full, rate, valid in [(True, 421000, True), (False, 845000, True),
                                  (True, 845000, False), (False, 421000, False)]:
            pll = int(rate == 845000)
            status = '/'.join([str(1 << pll)] * 4)
            mux = ['top', f'mif_pll_mux={pll} status={status}']
            source = 'mif-pll' if pll else 'bus'
            mux.extend(f'channel={i} source={source} select={1-pll} status={2-pll} '
                       f'pll_lock={pll} pll_enabled={pll}' for i in range(4))
            values = {'mif_trial': f'khz={rate} switches=1 error=0',
                      'mif_auto': f'active=1 hold=0 floor=421000 target={rate} khz={rate} error=0',
                      'mif_clock_sources': '\n'.join(mux), 'mif_int_floor_khz': '255000',
                      'cur_freq': '255000000'}
            fn = bus['sample']
            with self.subTest(full=full, rate=rate), \
                    patch.dict(fn.__globals__, read=lambda p: values[p.name]):
                if valid:
                    self.assertEqual(fn(full)['mif'], rate)
                else:
                    with self.assertRaises(RuntimeError):
                        fn(full)
