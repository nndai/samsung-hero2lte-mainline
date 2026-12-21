#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Capture the physical ACM console of the isolated hero2lte MIF image."""
import argparse
import base64
import hashlib
from collections import Counter
from pathlib import Path
import re
from statistics import mean
import time

import serial
from serial.tools.list_ports import comports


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
                    if marker in received.replace(b'\r', b''):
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
        port.write(f"sh /probe/mif-cycle.sh 8 {profile} || echo MIF_RAM_TEST=FAIL\n".encode())
        data = record(240, b"\nMIF_RAM_TEST=")
        # Capture the final status even if it crossed a USB packet boundary.
        if b"MIF_RAM_TEST=PASS" not in data and b"MIF_RAM_TEST=FAIL" not in data:
            data.extend(record(3, b"\n"))
        if b"MIF_RAM_TEST=PASS" not in data:
            raise RuntimeError('RAM test failed, see saved log')
    groups = {}
    for khz, switches, value in re.findall(
            rb'mif_power khz=(\d+) switches=(\d+) .*?power_mw=([\d.]+)', data):
        groups.setdefault((khz.decode(), switches.decode()), []).append(float(value))
    rates = {
        'adjacent': (1794, 1716, 1794),
        'boundary': (1794, 1352, 1539, 1794),
        'upper': (1794, 1716, 1539, 1716, 1794),
        'pll': (1794, 1716, 1539, 1352, 1144, 1014, 845, 1014, 1144, 1352, 1539, 1716, 1794),
    }[profile]
    expected = {(str(rate * 1000), str(i)) for i, rate in enumerate(rates)}
    if set(groups) != expected or any(
            len(v) != 8 for v in groups.values()):
        raise RuntimeError('incomplete power samples')
    for (khz, stage), series in sorted(groups.items(), key=lambda x: int(x[0][1])):
        print(f'phase={stage} mif_khz={khz} mean_mw={mean(series):.2f} n={len(series)}')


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
    parser.add_argument('--profile', choices=('adjacent', 'upper', 'boundary', 'pll'), default='adjacent')
    parser.add_argument('--require-ufs', action='store_true', help='check the read-only UFS trial')
    options = parser.parse_args()
    if options.require_ufs and options.profile != 'upper':
        parser.error('--require-ufs requires --profile upper')
    capture(options.log, options.probe_only, options.port, options.repair_taskset, options.command, options.meter, options.controller, options.profile, options.require_ufs)
