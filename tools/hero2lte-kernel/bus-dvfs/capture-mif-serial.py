#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Capture the physical ACM console of the isolated hero2lte MIF image."""
import argparse
import base64
import hashlib
from pathlib import Path
import re
from statistics import mean, median
import time


PLL = (1794, 1716, 1539, 1352, 1144, 1014, 845)
ALL = PLL + (676, 546, 421)
MIF_KHZ = {mhz * 1000 for mhz in ALL}
BUS3_HZ = {676: 1352000000, 546: 1092000000, 421: 841750000}
INT_MIN = dict(zip(ALL, (400000, 336000, 336000, 255000, 255000,
                         200000, 200000, 200000, 200000, 200000)))
# A53 kHz, M1 kHz, verified MIF MHz, number of physical transitions.
AUTO = {
    'auto': (
        (442000, 728000, 1794, 0),
        (442000, 728000, 1539, 2),
        (1586000, 728000, 1716, 3),
        (1586000, 1976000, 1716, 3),
        (442000, 1976000, 1716, 3),
        (442000, 2080000, 1794, 4),
        (442000, 728000, 1539, 6),
        (442000, 728000, 1794, 8),
    ),
    'auto-pll': (
        (442000, 728000, 1794, 12),
        (442000, 728000, 845, 18),
        (1586000, 728000, 1716, 23),
        (1586000, 1976000, 1716, 23),
        (442000, 1976000, 1716, 23),
        (442000, 2080000, 1794, 24),
        (442000, 728000, 845, 30),
        (442000, 728000, 1794, 36),
    ),
    'auto-full': (
        (442000, 728000, 1794, 18),
        (442000, 728000, 421, 27),
        (1586000, 728000, 1014, 31),
        (1586000, 1976000, 1539, 34),
        (442000, 1976000, 1539, 34),
        (442000, 2080000, 1794, 36),
        (442000, 728000, 421, 45),
        (442000, 728000, 1794, 54),
    ),
}
SWEEP = ALL + ALL[-2::-1]
STOP_LOW = ('low-pll', 'bus3-entry', 'lower')
PLL_TRIAL = ('vth-pll', 'auto-pll')
# This handset's ASV v8 BUCK1 selectors, independently of the ADC log.
PLL_VSEL = dict(zip(ALL, (100, 100, 96, 90, 77, 71, 68, 60, 60, 48)))


def console_bytes(data):
    return data.replace(b'\r', b'').replace(b'\x1b[?2004h', b'').replace(b'\x1b[?2004l', b'')
PROFILES = {
    'auto': tuple(row[2] for row in AUTO['auto']),
    'auto-full': SWEEP + tuple(row[2] for row in AUTO['auto-full'][1:]),
    'adjacent': (1794, 1716, 1794),
    'boundary': (1794, 1352, 1539, 1794),
    'upper': (1794, 1716, 1539, 1716, 1794),
    'pll': PLL + PLL[-2::-1],
    'vth-pll': PLL[:4] + PLL[2::-1],
    'auto-pll': PLL + PLL[-2::-1] + tuple(row[2] for row in AUTO['auto-pll'][1:]),
    'low-pll': PLL + PLL[-2:2:-1],
    'bus3-entry': PLL + (676,) + PLL[-1:2:-1],
    'lower': SWEEP[:-3],
    'bus3': SWEEP,
}


def check_automatic(lines, expected_rows):
    events = [s for s in lines if s.startswith(('MIF_HOLD ', 'MIF_AUTO '))]
    if len(events) != len(expected_rows):
        raise RuntimeError('incomplete automatic MIF observations')
    for i, (line, (little, big, rate, _)) in enumerate(zip(events, expected_rows)):
        marker, fields = line.split(' ', 1)
        active = i < len(expected_rows) - 1
        expected = dict(active=int(active), hold=int(i == 0), a53=little,
                        m1=big, khz=rate * 1000, error=0)
        if active:
            expected['target'] = rate * 1000
        values = {k: int(v) for k, v in (s.split('=') for s in fields.split())}
        if marker != ('MIF_AUTO' if i else 'MIF_HOLD') or not expected.items() <= values.items():
            raise RuntimeError(f'wrong automatic MIF state at phase {i}')
        if values.get('floor') not in MIF_KHZ or values['floor'] > values['khz']:
            raise RuntimeError(f'violated ECT minimum at phase {i}')


def read_pmic(phase, index):
    rows = [s for s in phase if s.startswith('id=')]
    if len(rows) != 1:
        raise RuntimeError(f'missing or repeated PMIC state at phase {index}')
    fields = dict(item.split('=') for item in rows[0].split())
    vals = {k: int(v, 16) for k, v in fields.items()}
    if (vals['id'] != 2 or vals['selmif'] != 0xff or vals['buck1_ramp'] != 1
            or vals['vth'] not in (0, 4) or not 96 <= vals['buck7_vsel'] <= 160
            or vals['asv_dvs'] >> 5 not in (3, 4, 5, 6) or vals['asv_dvs'] & 7):
        raise RuntimeError(f'unexpected PMIC setup at phase {index}')
    return vals


def verify_ufs_hashes(lines, rates):
    rows = [s.split()[1:] for s in lines if s.startswith('MIF_UFS_SHA256 ')]
    if len(rows) != 6 * len(rates):
        raise RuntimeError('incomplete UFS hash samples')
    baseline = {}
    for i, rate in enumerate(rates):
        stage = str(rate) if i else 'baseline'
        for j, part in enumerate(('sda14', 'sda18')):
            group = rows[i * 6 + j * 3:i * 6 + j * 3 + 3]
            values = []
            for row in group:
                if (len(row) != 4 or row[:2] != [stage, part] or
                        not row[2].isdigit() or not re.fullmatch('[0-9a-f]{64}', row[3])):
                    raise RuntimeError('invalid UFS hash sample')
                values.append((int(row[2]), row[3]))
            if not i:
                first, middle, last = (x[0] for x in values)
                if first or not 0 < middle < last or middle != (last + 4) // 2:
                    raise RuntimeError('invalid UFS sample offsets')
                baseline[part] = values
            elif values != baseline[part]:
                raise RuntimeError(f'UFS data mismatch at phase {i} on {part}')


def verify_capture(data, profile, require_ufs, vendor_rails=False, require_pll_mux=False):
    """Reject missing, repeated or reordered physical observations."""
    rates = PROFILES[profile]
    lines = console_bytes(data).decode(errors='replace').splitlines()
    if lines.count('MIF_RAM_TEST=PASS') != 1 or 'MIF_RAM_TEST=FAIL' in lines:
        raise RuntimeError('RAM test failed, see saved log')
    if lines.count('MIF_RETENTION_OK') != len(rates):
        raise RuntimeError('incomplete RAM retention checks')
    if profile in AUTO:
        check_automatic(lines, AUTO[profile])
    stops = [s for s in lines if s.startswith('MIF_LOWER_ONLY_END=')]
    if stops != (['MIF_LOWER_ONLY_END=1352'] if profile in STOP_LOW else []):
        raise RuntimeError('wrong Vth boundary stop marker')
    reads = [line for line in lines if line.startswith('MIF_UFS_READ_OK ')]
    writes = [line.split() for line in lines if line.startswith('MIF_UFS_RW_OK ')]
    if writes or 'MIF_UFS_RW_TEST=PASS' in lines:
        stages = ['baseline'] + [str(rate) for rate in rates[1:]]
        if (profile != 'auto-pll' or reads or len(writes) != len(stages) or
                lines.count('MIF_UFS_RW_TEST=PASS') != 1 or
                any(len(row) != 3 or row[1] != stage or row[2] != writes[0][2] or
                    not re.fullmatch('[0-9a-f]{64}', row[2])
                    for row, stage in zip(writes, stages))):
            raise RuntimeError('invalid writable UFS integrity trace')
    if require_ufs or reads or 'MIF_UFS_RO_TEST=PASS' in lines:
        expected = [f'MIF_UFS_READ_OK {rate if i else "baseline"} {part}'
                    for i, rate in enumerate(rates) for part in ('sda14', 'sda18')]
        if (profile not in ('upper', 'auto', 'auto-pll', 'auto-full') or reads != expected or
                lines.count('MIF_UFS_RO_TEST=PASS') != 1):
            raise RuntimeError('incomplete or unexpected read-only UFS checks')
        if profile in ('auto-pll', 'auto-full'):
            verify_ufs_hashes(lines, rates)

    expanded = profile == 'auto-full' and any(
        line.startswith(('INT_OPPS ', 'INT_OK ', 'INT_AUTO ', 'INT_MIF_FULL_SWEEP=')) for line in lines)
    if expanded:
        if lines.count('INT_MIF_FULL_SWEEP=PASS') != 1:
            raise RuntimeError('missing combined INT/MIF completion marker')
        levels = [690, 680, 670, 660, 650, 640, 630, 620, 610, 600, 468, 400, 336, 255, 200]
        clocks = [528]*3 + [468]*2 + [400]*7 + [336, 264, 200]
        opps = 'INT_OPPS ' + ' '.join(str(i * 1000000) for i in reversed(levels))
        if [s for s in lines if s.startswith('INT_OPPS ')] != [opps]:
            raise RuntimeError('wrong advertised INT levels')
        seq = [f'INT_OK id={opp} bus0={bus}' for opp, bus in zip(levels, clocks)]
        expected = seq + seq[-2::-1]
        if reads or writes:
            expected = [row for row in expected if 'id=200 ' not in row]
        if [s for s in lines if s.startswith('INT_OK ')] != expected:
            raise RuntimeError('incomplete INT sweep or BUS0 mismatch')
        events = [s.split()[1:] for s in lines if s.startswith('INT_AUTO ')]
        if len(events) != len(AUTO[profile]) - 1:
            raise RuntimeError('incomplete INT QoS trace')
        for values, (_, _, rate, _) in zip(events, AUTO[profile][1:]):
            fields = {k: int(v) for k, v in (s.split('=') for s in values)}
            floor = max(INT_MIN[rate], 255000 if reads or writes else 0)
            if (fields['mif'] != rate or fields['floor'] != floor or
                    fields['actual'] < floor * 1000 or fields['actual'] not in
                    {opp * 1000000 for opp in levels}):
                raise RuntimeError('wrong INT domain vote')

    check_mux = require_pll_mux or any(line.startswith('mif_pll_mux=') for line in lines)
    starts = [i for i, line in enumerate(lines) if line.startswith('MIF_SOURCE ')]
    if len(starts) != len(rates):
        raise RuntimeError('incomplete physical clock observations')
    results = []
    auto_start = len(rates) - len(AUTO.get(profile, ()))
    stress = [line.split() for line in lines if line.startswith('MIF_STRESS ')]
    if stress:
        if profile != 'auto-pll' or not writes or len(stress) != 300:
            raise RuntimeError('incomplete native MIF stress transitions')
        for i, row in enumerate(stress):
            expected = ['MIF_STRESS', str(i // 2 + 1),
                        '1794000' if i % 2 == 0 else '845000', str(30 + (i + 1) * 6)]
            if row[:4] != expected or len(row) != 5:
                raise RuntimeError('unexpected native MIF stress transition')
        if [s for s in lines if s.startswith('MIF_STRESS_RETENTION_OK ')] != [
                f'MIF_STRESS_RETENTION_OK {i}' for i in range(10, 151, 10)]:
            raise RuntimeError('incomplete stress RAM retention checks')
    boot = None
    calibrated = False
    crossed = False
    up = down = missed = no_echo = 0
    echoes = []
    for i, (start, end, rate) in enumerate(zip(starts, starts[1:] + [len(lines)], rates)):
        phase = lines[start:end]
        switches = AUTO[profile][i - auto_start][3] if i >= auto_start else i
        if stress and i == len(rates) - 1:
            switches += len(stress) * 6
        complete = (i == len(rates) - 1 and profile not in STOP_LOW or
                    profile in ('auto-full', 'auto-pll') and i == auto_start)
        state = (f'khz={rate * 1000} switches={switches} armed={int(i > 0)} '
                 f'complete={int(complete)} error=0')
        floor = INT_MIN[rate]
        if profile in ('auto-pll', 'auto-full') and (reads or writes):
            floor = max(floor, 255000)
        if phase[0] != f'MIF_SOURCE {state} int_khz={floor if i else 0}':
            raise RuntimeError(f'wrong MIF state or INT request at phase {i}')
        bus = rate in BUS3_HZ
        top = f'top_bus_sel={3 if bus else 0} bus3_pll_hz={BUS3_HZ.get(rate, 1872000000)}'
        if check_mux:
            pll_sel = int(not bus)
            status = '/'.join([str(1 << pll_sel)] * 4)
            observed_mux = [s for s in phase if s.startswith('mif_pll_mux=')]
            if observed_mux != [f'mif_pll_mux={pll_sel} status={status}']:
                raise RuntimeError(f'wrong MIF PLL mux or channel readback at phase {i}')
        # S-Boot can leave the unused bus parent at 2. Only the boot
        # phase permits this, with all four channels on the locked MIF PLL.
        observed = [s for s in phase if s.startswith('top_bus_sel=')]
        boot_parent = i == 0 and observed == ['top_bus_sel=2 bus3_pll_hz=1872000000']
        if observed != [top] and not boot_parent:
            raise RuntimeError(f'wrong BUS3 frequency or TOP mux at phase {i}')
        if profile == 'bus3-entry' and bus:
            con = [s for s in phase if s.startswith('con0=')]
            if len(con) != 1 or not re.fullmatch(
                    r'con0=[0-9a-f]{8} lock=450 expected_lock=450 pms_flags_match=1', con[0]):
                raise RuntimeError('missing PLL14170 control or lock verification')
            raw = int(con[0][5:13], 16)
            # Enabled and locked at 26 MHz * 156 / 3 with donor control bits.
            if raw & 0xa7ff3f27 != 0xa09c0320:
                raise RuntimeError('wrong BUS3 PMS at 676 MHz')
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
        pmic = read_pmic(phase, i)
        if boot is None:
            boot = pmic
        if rate < 1539:
            calibrated = crossed = True
        if rate == 1794:
            calibrated = False
        expected_dvs = (boot['dvs'] & 7) | boot['asv_dvs'] if calibrated else boot['dvs']
        if (pmic['buck7_vsel'] != boot['buck7_vsel'] or pmic['dvs'] != expected_dvs
                or pmic['asv_dvs'] != boot['asv_dvs']):
            raise RuntimeError(f'BUCK7 or LDO9 DVS mismatch at phase {i}')
        if profile in PLL_TRIAL or expanded:
            if pmic['buck1_vsel'] != PLL_VSEL[rate]:
                raise RuntimeError(f'wrong BUCK1 ASV voltage at phase {i}')
            ldo9 = 0x56 if vendor_rails and bus else 0xd6
            if vendor_rails and pmic['buck1_ctrl'] & 0xc0 != (0x80 if bus else 0xc0):
                raise RuntimeError(f'wrong BUCK1 mode at phase {i}')
            if (pmic['buck7_vsel'], pmic['ldo9'], pmic['dvs'], pmic['asv_dvs']) != (
                    0x80, ldo9, 0x8e, 0x88):
                raise RuntimeError(f'unexpected PLL trial rails at phase {i}')
            if i and rates[i-1] >= 1539 > rate:
                down += 1
                no_echo = 0
            if stress and i == len(rates) - 1:
                stress_up = [s for s in lines if 'hero_mif: Vth requested=04 ' in s][up:-1]
                if len(stress_up) != len(stress) // 2:
                    raise RuntimeError('incomplete stress Vth command history')
                extra_echoes = ['readback=04 ' in s for s in stress_up]
                echoes.extend(extra_echoes)
                up += len(stress_up)
                down += len(stress_up)
                missed += extra_echoes.count(False)
            if i and rates[i-1] < 1539 <= rate:
                up += 1
                no_echo = int(pmic['vth'] == 0)
                missed += no_echo
                echoes.append(not no_echo)
            marker = (f'MIF_VTH trial=1 up={up} down={down} '
                      f'unconfirmed={missed} no_echo={no_echo}')
            # Expanded captures print a final readback after stopping retention.
            copies = 2 if expanded and i == len(rates) - 1 else 1
            if (no_echo and boot['vth'] or
                    [s for s in phase if s.startswith('MIF_VTH ')] != [marker] * copies):
                raise RuntimeError(f'wrong Vth command evidence at phase {i}')
        if crossed and pmic['vth'] != (4 if rate >= 1539 and not no_echo else 0):
            raise RuntimeError(f'Vth readback mismatch at phase {i}')
        samples = [s for s in phase if s.startswith('mif_power ')]
        if len(samples) != 8 or any(not s.startswith(f'mif_power {state} ') for s in samples):
            raise RuntimeError(f'wrong power sample count or state at phase {i}')
        uv = 300000 + pmic['buck1_vsel'] * 6250
        if any(f' voltage_uv={uv} ' not in s for s in samples):
            raise RuntimeError(f'BUCK1 selector and voltage disagree at phase {i}')
        values = [float(s.split('power_mw=')[1]) for s in samples]
        results.append((rate, mean(values)))
    if expanded and (up != down or up != 3):
        raise RuntimeError('incomplete Vth crossings in full sweep')
    if profile in PLL_TRIAL:
        commands = [s.split('hero_mif: Vth requested=')[1] for s in lines
                    if 'hero_mif: Vth requested=' in s]
        if len(commands) != up + down or up != down or not up:
            raise RuntimeError('incomplete Vth command trace')
        for i, line in enumerate(commands):
            if i % 2:
                pattern = r'04 readback=(00 checks=6|04 checks=[1-6]) changed=1'
            else:
                pattern = r'00 readback=00 checks=[1-6] changed=[01]'
            if not re.fullmatch(pattern, line):
                raise RuntimeError('wrong Vth command order or result')
        if [s.startswith('04 readback=04') for s in commands[1::2]] != echoes:
            raise RuntimeError('Vth echo history mismatch')
        for echoed, command in zip(echoes, commands[2::2]):
            if not echoed and not command.endswith('changed=1'):
                raise RuntimeError('missing paired Vth down write')
    return results


def wait_int_ready(port, record, attempts=30, fixed=False, expanded=False):
    """Keep MIF at its boot clock through the INT boot QoS release."""
    for n in range(attempts):
        path = b'/sys/class/devfreq/hero-int/'
        files = path + b'cur_freq'
        if fixed:
            files += b' ' + path + b'min_freq'
        port.write(b'cat ' + files + b'; /bin/echo MIF_INT_END\n')
        data = record(4, b'\nMIF_INT_END\n').replace(b'\r', b'')
        rates = [line for line in data.splitlines() if line.isdigit()]
        if rates == ([b'528000000'] * 2 if fixed else [b'400000000']):
            return
        if fixed or rates != ([b'690000000'] if expanded else [b'528000000']):
            raise RuntimeError('unexpected INT clock before MIF trial')
        if n + 1 < attempts:
            time.sleep(2)
    raise RuntimeError('INT still at boot frequency, MIF left untouched')


def connect(timeout, path):
    import serial
    from serial.tools.list_ports import comports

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


def capture(log, probe_only, path, repair_taskset, command, meter, controller,
            profile, require_ufs, previous=False, packaged=False, trace_int=False, vendor_rails=False, samsung318_timing=False, wfi_only=False, match_44_int=False):
    import serial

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
                    clean = console_bytes(received)
                    if marker in clean or b"\nMIF_RAM_TEST=FAIL\n" in clean:
                        return clean
            raise RuntimeError('console timed out, see saved log')

        for _ in range(3):
            try:
                port.write(b"\x03\n/bin/echo MIF_USB_OK\n")
                record(3, b"\nMIF_USB_OK\n")
                break
            except (serial.SerialTimeoutException, RuntimeError):
                pass
        else:
            raise RuntimeError('no response through the RAM test console')
        if previous:
            port.write(b'cat /run/previous-mif.log; '
                       b"grep -ah 'hero_mif_phy:' /sys/fs/pstore/console-ramoops-* 2>/dev/null; "
                       b'/bin/echo MIF_PREVIOUS_END\n')
            saved = record(10, b"\nMIF_PREVIOUS_END\n").replace(b'\r', b'')
            rows = saved.decode(errors='replace').splitlines()
            trail = [row for row in rows
                     if any(tag in row for tag in ('hero_mif:', 'hero_bus:', 'hero-int:'))]
            phy = [row for row in rows if re.search(r'hero_mif_phy: ch=[0-3] ', row)]
            if not trail and not phy:
                raise RuntimeError('no saved MIF console trail in this boot')
            print('\n'.join(trail[-16:] + phy[-8:]))
            return
        def upload(source, dest):
            contents = source.read_bytes()
            encoded = base64.b64encode(contents)
            port.write(f"base64 -d > {dest} <<'MIF_METER_EOF'\n".encode())
            for i in range(0, len(encoded), 240):
                port.write(encoded[i:i+240] + b"\n")
                pending = port.read(port.in_waiting) if port.in_waiting else b''
                if pending:
                    output.write(pending)
            port.write(b"MIF_METER_EOF\n")
            hashed = hashlib.sha256(contents).hexdigest()
            port.write(f'echo "{hashed}  {dest}" | sha256sum -c - && /bin/echo MIF_HASH_OK\n'.encode())
            record(8, b"\nMIF_HASH_OK\n")

        if trace_int or wfi_only or (controller and profile == 'auto-full'):
            port.write(b'cat /proc/sys/kernel/hostname /sys/module/hero_bus/parameters/mif_trial; '
                       b'ls /sys/class/block; /bin/echo INT_TRACE_END\n')
            state = record(5, b'\nINT_TRACE_END\n').splitlines()
            if (b'hero2lte-mif-ram' not in state or
                    b'khz=1794000 switches=0 armed=0 complete=0 error=0' not in state or
                    any(re.search(rb'\b(?:sd[a-z]|mmcblk[0-9])', s) for s in state)):
                raise RuntimeError('BUS diagnostics require fresh isolated RAM without UFS or SD')
            if wfi_only:
                upload(Path(__file__).with_name('ram-wfi-only.sh'), '/run/ram-wfi-only.sh')
                port.write(b'sh /run/ram-wfi-only.sh\n')
                record(8, b'\nMIF_WFI_ONLY\n')
            if trace_int:
                upload(Path(__file__).with_name('int-trace') / 'int_trace.ko', '/run/int_trace.ko')
                port.write(b'insmod /run/int_trace.ko && /bin/echo INT_TRACE_READY\n')
                record(5, b'\nINT_TRACE_READY\n')

        args = 'inspect_only=1'
        if controller and profile == 'auto-full':
            args += ' mif_pll_trial=1 mif_bus3_trial=1'
            if vendor_rails:
                args += ' mif_vendor_rails=1'
            if samsung318_timing:
                args += ' mif_samsung318_timing=1'
        ubuntu_overlay = False
        cycle = '/probe/mif-cycle.sh'
        if match_44_int:
            cycle = '/run/mif-cycle.sh'
            upload(Path(__file__).with_name('mif-cycle.sh'), cycle)
        if profile in PLL_TRIAL:
            if (not controller and not packaged) or command or probe_only or repair_taskset:
                raise ValueError('PLL trials require --controller and a fresh isolated RAM boot')
            port.write(b'cat /proc/sys/kernel/hostname /sys/module/hero_bus/parameters/mif_trial; '
                       b'if [ -r /probe/ufs-ubuntu-overlay ]; then cat /probe/ufs-ubuntu-overlay; fi; '
                       b'/bin/echo MIF_PREFLIGHT_END\n')
            pre = record(5, b'\nMIF_PREFLIGHT_END\n').replace(b'\r', b'').splitlines()
            ubuntu_overlay = require_ufs and b'ss7e-ubuntu-overlay' in pre
            if ((b'hero2lte-mif-ram' not in pre and
                 not (require_ufs and b'ss7e-ubuntu-overlay' in pre)) or
                    b'khz=1794000 switches=0 armed=0 complete=0 error=0' not in pre):
                raise RuntimeError('isolated fresh RAM boot required')
            args += ' mif_pll_trial=1'
            if not packaged or ubuntu_overlay:
                cycle = '/run/mif-pll-cycle.sh'
                upload(Path(__file__).with_name('mif-cycle.sh'), cycle)
            if packaged:
                port.write(b'rmmod hero_bus && insmod /probe/hero_bus.ko inspect_only=1 mif_pll_trial=1 && /bin/echo MIF_MODULE_READY\n')
                record(8, b'\nMIF_MODULE_READY\n')
        for module, target, loadargs in (
            (controller, 'hero_bus', args),
            (meter, 's2mps16_meter', ''),
        ):
            if not module:
                continue
            upload(module, '/run/test-module.ko')
            install = (f'{{ if grep -q "^{target} " /proc/modules; then rmmod {target}; fi; }} && '
                       f'insmod /run/test-module.ko {loadargs} && /bin/echo MIF_MODULE_READY\n')
            port.write(install.encode())
            record(8, b"\nMIF_MODULE_READY\n")
        port.write(b'p=/sys/module/hero_bus/parameters/mif_verbose; '
                   b'if [ -w "$p" ]; then echo 1 > "$p"; fi\n')
        if command:
            port.write((command + "; /bin/echo MIF_CMD_END\n").encode())
            print(record(10, b"\nMIF_CMD_END\n").decode(errors="replace"))
            return
        if probe_only:
            return
        wait_int_ready(port, record, fixed=ubuntu_overlay, expanded=profile == 'auto-full')
        if repair_taskset:
            port.write(b"sed -i '/taskset -c 4/d; s/taskset -c 0 //' /probe/mif-cycle.sh\n")
        env = 'MIF_MATCH_44_INT=1 ' if match_44_int else ''
        job = f"{env}sh {cycle} 8 {profile} {int(require_ufs)}"
        port.write((job + " || echo MIF_RAM_TEST=FAIL\n").encode())
        data = record(60 + 22 * len(PROFILES[profile]), b"\nMIF_RAM_TEST=PASS\n")
    report(data, profile, require_ufs, vendor_rails)


def report(data, profile, require_ufs, vendor_rails=False, require_pll_mux=False):
    results = verify_capture(data, profile, require_ufs, vendor_rails, require_pll_mux)
    for stage, (rate, mw) in enumerate(results):
        print(f'phase={stage} mif_khz={rate * 1000} mean_mw={mw:.2f} n=8')
    if profile in PLL_TRIAL:
        missed = data.count(b'hero_mif: Vth requested=04 readback=00')
        print(f'Vth up commands without matching readback: {missed}')
    rows = [s.split() for s in data.splitlines() if s.startswith(b'MIF_BOARD ')]
    if b'MIF_UFS_RW_TEST=PASS' in data and not rows and b'MIF_STRESS_DONE ' not in data:
        raise RuntimeError('missing native whole-device power measurement')
    if rows:
        phases = (b'fixed-before', b'auto', b'fixed-after')
        if len(rows) != 36 or [row[1] for row in rows] != [p for p in phases for _ in range(12)]:
            raise RuntimeError('incomplete whole-device power measurements')
        values = []
        for phase in phases:
            watts = [-int(uv) * int(ua) / 10**12 for _, tag, uv, ua, _ in rows if tag == phase]
            if min(watts) <= 0:
                raise RuntimeError('battery was not discharging during the sample')
            values.append(median(watts))
            print(f'{phase.decode()} median_w={values[-1]:.3f} n=12')
        print(f'idle delta_w={(values[0] + values[2]) / 2 - values[1]:.3f}')
    print(f'PASS {profile} observations={len(results)}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--verify-log', action='store_true',
                        help='verify a saved capture without opening a serial device')
    parser.add_argument('--probe-only', action='store_true')
    parser.add_argument('--require-pll-mux', action='store_true',
                        help='require the shared MIF PLL mux readback when verifying a saved log')
    parser.add_argument('--previous', action='store_true',
                        help='save the previous pstore MIF trail without running a trial')
    parser.add_argument('--port', help='verified MIF console if USB serial is unavailable')
    parser.add_argument('--repair-taskset', action='store_true',
                        help='remove taskset in the writable RAM root of the first image')
    parser.add_argument('--command', help='run one diagnostic command on the isolated test shell')
    parser.add_argument('--meter', type=Path, help='install verified meter into RAM before the test')
    parser.add_argument('--controller', type=Path, help='install a verified replacement hero_bus into RAM')
    parser.add_argument('--packaged-controller', action='store_true',
                        help='load the controller and test from the verified BOOT package')
    parser.add_argument('--profile', choices=PROFILES, default='adjacent')
    parser.add_argument('--require-ufs', action='store_true', help='check the read-only UFS trial')
    parser.add_argument('--trace-int', action='store_true',
                        help='read ISP0 mux transitions on the isolated auto-full RAM test')
    parser.add_argument('--vendor-rails', action='store_true',
                        help='compare vendor BUCK1/LDO9 modes in the isolated RAM controller')
    parser.add_argument('--samsung318-timing', action='store_true',
                        help='compare the 3.18 timing lookup in the isolated RAM controller')
    parser.add_argument('--wfi-only', action='store_true',
                        help='isolate CPU idle on the packaged RAM-only controller')
    parser.add_argument('--match-44-int', action='store_true',
                        help='match the Samsung 4.4 INT floor after the RAM sweep')
    options = parser.parse_args()
    if options.require_pll_mux and not options.verify_log:
        parser.error('--require-pll-mux requires --verify-log')
    if options.match_44_int and (options.profile != 'auto-full' or options.require_ufs or
                                  options.meter or options.trace_int or options.vendor_rails or
                                  options.samsung318_timing or options.wfi_only or options.command or options.probe_only or
                                  options.previous or options.verify_log or options.repair_taskset):
        parser.error('--match-44-int requires a normal isolated auto-full run')
    if options.wfi_only and (options.profile != 'auto-full' or options.require_ufs or
                             options.controller or options.meter or options.trace_int or
                             options.command or options.probe_only or options.previous or
                             options.verify_log or options.repair_taskset):
        parser.error('--wfi-only requires the packaged isolated auto-full path')
    if options.samsung318_timing and (options.profile != 'auto-full' or options.require_ufs or
                                      not options.controller or options.vendor_rails or
                                      options.command or options.probe_only or options.previous):
        parser.error('--samsung318-timing requires an isolated auto-full controller')
    if options.vendor_rails and (options.profile != 'auto-full' or options.require_ufs or
                                 not (options.controller or options.verify_log) or
                                 options.command or options.probe_only or options.previous):
        parser.error('--vendor-rails requires an isolated auto-full controller or log')
    if options.trace_int and (options.profile != 'auto-full' or options.require_ufs or
                              options.command or options.probe_only or options.previous or
                              options.verify_log or options.meter or options.controller or
                              options.repair_taskset or options.packaged_controller):
        parser.error('--trace-int requires an isolated auto-full run')
    if options.packaged_controller and (options.profile not in PLL_TRIAL or options.controller
                                        or options.previous or options.verify_log):
        parser.error('--packaged-controller requires a live PLL trial without --controller')
    if options.previous:
        if (options.command or options.repair_taskset or options.controller or options.meter
                or options.require_ufs or options.probe_only):
            parser.error('--previous only reads the saved pstore trail')
    if options.require_ufs and options.profile not in ('upper', 'auto', 'auto-pll', 'auto-full'):
        parser.error('--require-ufs requires --profile upper, auto, auto-pll or auto-full')
    if options.verify_log:
        if (options.port or options.probe_only or options.previous or options.repair_taskset
                or options.command or options.controller or options.meter):
            parser.error('--verify-log cannot be combined with device operations')
        report(options.log.read_bytes(), options.profile, options.require_ufs,
               options.vendor_rails, options.require_pll_mux)
    else:
        capture(options.log, options.probe_only, options.port, options.repair_taskset,
                options.command, options.meter, options.controller, options.profile,
                options.require_ufs, options.previous, options.packaged_controller, options.trace_int,
                options.vendor_rails, options.samsung318_timing, options.wfi_only,
                options.match_44_int)
