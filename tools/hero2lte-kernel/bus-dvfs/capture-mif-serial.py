#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Capture the physical ACM console of the isolated hero2lte MIF image."""
import argparse
import base64
import hashlib
from pathlib import Path
import re
from statistics import mean
import time

import serial
from serial.tools.list_ports import comports


PLL = (1794, 1716, 1539, 1352, 1144, 1014, 845)
ALL = PLL + (676, 546, 421)
MIF_KHZ = {mhz * 1000 for mhz in ALL}
BUS3_HZ = {676: 1352000000, 546: 1092000000, 421: 841750000}
INT_MIN = dict(zip(ALL, (400000, 336000, 336000, 255000, 255000,
                         200000, 200000, 200000, 200000, 200000)))
# A53 kHz, M1 kHz, verified MIF MHz, number of physical transitions.
AUTO = (
    (442000, 728000, 1794, 0),
    (442000, 728000, 1539, 2),
    (1586000, 728000, 1716, 3),
    (1586000, 1976000, 1716, 3),
    (442000, 1976000, 1716, 3),
    (442000, 2080000, 1794, 4),
    (442000, 728000, 1539, 6),
    (442000, 728000, 1794, 8),
)
PROFILES = {
    'auto': tuple(row[2] for row in AUTO),
    'adjacent': (1794, 1716, 1794),
    'boundary': (1794, 1352, 1539, 1794),
    'upper': (1794, 1716, 1539, 1716, 1794),
    'pll': PLL + PLL[-2::-1],
    'bus3': ALL + ALL[-2::-1],
}


def check_automatic(lines):
    events = [s for s in lines if s.startswith(('MIF_HOLD ', 'MIF_AUTO '))]
    if len(events) != len(AUTO):
        raise RuntimeError('incomplete automatic MIF observations')
    for i, (line, (little, big, rate, _)) in enumerate(zip(events, AUTO)):
        marker, fields = line.split(' ', 1)
        active = i < len(AUTO) - 1
        expected = dict(active=int(active), hold=int(i == 0), a53=little,
                        m1=big, khz=rate * 1000, error=0)
        if active:
            expected['target'] = rate * 1000
        values = {k: int(v) for k, v in (s.split('=') for s in fields.split())}
        if marker != ('MIF_AUTO' if i else 'MIF_HOLD') or not expected.items() <= values.items():
            raise RuntimeError(f'wrong automatic MIF state at phase {i}')
        if values.get('floor') not in MIF_KHZ or values['floor'] > values['khz']:
            raise RuntimeError(f'violated ECT minimum at phase {i}')


def verify_capture(data, profile, require_ufs):
    """Reject missing, repeated or reordered physical observations."""
    rates = PROFILES[profile]
    lines = data.replace(b'\r', b'').decode(errors='replace').splitlines()
    if lines.count('MIF_RAM_TEST=PASS') != 1 or 'MIF_RAM_TEST=FAIL' in lines:
        raise RuntimeError('RAM test failed, see saved log')
    if lines.count('MIF_RETENTION_OK') != len(rates):
        raise RuntimeError('incomplete RAM retention checks')
    if profile == 'auto':
        check_automatic(lines)
    reads = [line for line in lines if line.startswith('MIF_UFS_READ_OK ')]
    if require_ufs or reads or 'MIF_UFS_RO_TEST=PASS' in lines:
        expected = [f'MIF_UFS_READ_OK {rate if i else "baseline"} {part}'
                    for i, rate in enumerate(rates) for part in ('sda14', 'sda18')]
        if (profile not in ('upper', 'auto') or reads != expected or
                lines.count('MIF_UFS_RO_TEST=PASS') != 1):
            raise RuntimeError('incomplete or unexpected read-only UFS checks')

    starts = [i for i, line in enumerate(lines) if line.startswith('MIF_SOURCE ')]
    if len(starts) != len(rates):
        raise RuntimeError('incomplete physical clock observations')
    results = []
    for i, (start, end, rate) in enumerate(zip(starts, starts[1:] + [len(lines)], rates)):
        phase = lines[start:end]
        switches = AUTO[i][3] if profile == 'auto' else i
        state = (f'khz={rate * 1000} switches={switches} armed={int(i > 0)} '
                 f'complete={int(i == len(rates) - 1)} error=0')
        if phase[0] != f'MIF_SOURCE {state} int_khz={INT_MIN[rate] if i else 0}':
            raise RuntimeError(f'wrong MIF state or INT request at phase {i}')
        bus = rate in BUS3_HZ
        top = f'top_bus_sel={3 if bus else 0} bus3_pll_hz={BUS3_HZ.get(rate, 1872000000)}'
        if [s for s in phase if s.startswith('top_bus_sel=')] != [top]:
            raise RuntimeError(f'wrong BUS3 frequency or TOP mux at phase {i}')
        channels = [s for s in phase if s.startswith('channel=')]
        if len(channels) != 4:
            raise RuntimeError(f'missing channel at phase {i}')
        for ch, line in enumerate(channels):
            source = 'bus' if bus else 'mif-pll'
            lock = '[01]' if bus else '1'
            fmt = (f'channel={ch} source={source} select={int(bus)} status={1 << int(bus)} '
                   f'pll_lock={lock} pll_enabled={int(not bus)}')
            if not re.fullmatch(fmt, line):
                raise RuntimeError(f'wrong source at phase {i} channel {ch}')
        if sum(s.endswith(' buck1_ramp=1') for s in phase) != 1:
            raise RuntimeError(f'wrong BUCK1 ramp at phase {i}')
        samples = [s for s in phase if s.startswith('mif_power ')]
        if len(samples) != 8 or any(not s.startswith(f'mif_power {state} ') for s in samples):
            raise RuntimeError(f'wrong power sample count or state at phase {i}')
        values = [float(s.split('power_mw=')[1]) for s in samples]
        results.append((rate, mean(values)))
    return results


def connect(timeout, path):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        ports = [p for p in comports()
                 if p.vid == 0x1D6B and p.pid == 0x0104 and
                 (p.device == path if path else p.serial_number == 'SS7E-RAM-MIF')]
        if len(ports) == 1:
            return serial.Serial(ports[0].device, 115200, timeout=.3, write_timeout=3)
        if len(ports) > 1:
            raise RuntimeError('more than one MIF test console')
        time.sleep(.5)
    raise RuntimeError('MIF RAM test USB console did not enumerate')


def capture(log, probe_only, path, repair_taskset, command, meter, controller, profile, require_ufs):
    with connect(35, path) as port, log.open('xb') as output:
        def record(duration, marker):
            end = time.monotonic() + duration
            received = bytearray()
            while time.monotonic() < end:
                pending = port.read(port.in_waiting or 1)
                if pending:
                    output.write(pending)
                    output.flush()
                    received.extend(pending)
                    clean = received.replace(b'\r', b'')
                    if marker in clean or b"\nMIF_RAM_TEST=FAIL\n" in clean:
                        return received
            raise RuntimeError('console timed out, see saved log')

        for _ in range(3):
            try:
                port.write(b"\n/bin/echo MIF_USB_OK\n")
                record(3, b"\nMIF_USB_OK\n")
                break
            except (serial.SerialTimeoutException, RuntimeError):
                pass
        else:
            raise RuntimeError('no response through the RAM test console')
        for module, target, loadargs in (
            (controller, 'hero_bus', 'inspect_only=1'),
            (meter, 's2mps16_meter', ''),
        ):
            if not module:
                continue
            contents = module.read_bytes()
            encoded = base64.b64encode(contents)
            port.write(b"base64 -d > /run/test-module.ko <<'MIF_METER_EOF'\n")
            for i in range(0, len(encoded), 240):
                port.write(encoded[i:i+240] + b"\n")
                pending = port.read(port.in_waiting) if port.in_waiting else b''
                if pending:
                    output.write(pending)
            port.write(b"MIF_METER_EOF\n")
            hashed = hashlib.sha256(contents).hexdigest()
            install = (f'echo "{hashed}  /run/test-module.ko" | sha256sum -c - && '
                       f'{{ if grep -q "^{target} " /proc/modules; then rmmod {target}; fi; }} && '
                       f'insmod /run/test-module.ko {loadargs} && /bin/echo MIF_MODULE_READY\n')
            port.write(install.encode())
            record(8, b"\nMIF_MODULE_READY\n")
        if command:
            port.write((command + "; /bin/echo MIF_CMD_END\n").encode())
            print(record(10, b"\nMIF_CMD_END\n").decode(errors="replace"))
            return
        if probe_only:
            return
        if repair_taskset:
            port.write(b"sed -i '/taskset -c 4/d; s/taskset -c 0 //' /probe/mif-cycle.sh\n")
        job = f"sh /probe/mif-cycle.sh 8 {profile} {int(require_ufs)}"
        port.write((job + " || echo MIF_RAM_TEST=FAIL\n").encode())
        data = record(60 + 22 * len(PROFILES[profile]), b"\nMIF_RAM_TEST=PASS\n")
    for stage, (rate, mw) in enumerate(verify_capture(data, profile, require_ufs)):
        print(f'phase={stage} mif_khz={rate * 1000} mean_mw={mw:.2f} n=8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--probe-only', action='store_true')
    parser.add_argument('--port', help='verified MIF console if USB serial is unavailable')
    parser.add_argument('--repair-taskset', action='store_true',
                        help='remove taskset in the writable RAM root of the first image')
    parser.add_argument('--command', help='run one diagnostic command on the isolated test shell')
    parser.add_argument('--meter', type=Path, help='install verified meter into RAM before the test')
    parser.add_argument('--controller', type=Path, help='install a verified replacement hero_bus into RAM')
    parser.add_argument('--profile', choices=PROFILES, default='adjacent')
    parser.add_argument('--require-ufs', action='store_true', help='check the read-only UFS trial')
    options = parser.parse_args()
    if options.require_ufs and options.profile not in ('upper', 'auto'):
        parser.error('--require-ufs requires --profile upper or auto')
    capture(options.log, options.probe_only, options.port, options.repair_taskset, options.command, options.meter, options.controller, options.profile, options.require_ufs)
