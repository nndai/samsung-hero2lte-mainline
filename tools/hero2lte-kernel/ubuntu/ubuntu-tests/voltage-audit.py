"""Run as root on hero2lte with drivers/cpufreq/hero2lte.c on stdin."""
import re
import sys
import time
from pathlib import Path

pairs = re.findall(r'\.frequency = (\d+), \.driver_data = (\d+)', sys.stdin.read())
points = {int(khz): int(uv) for khz, uv in pairs}
if len(points) != 28:
    sys.exit('Expected the 28 CPU setpoints from drivers/cpufreq/hero2lte.c')
bus = Path('/sys/module/hero_bus/parameters')
rails = Path('/sys/bus/platform/devices/cpu-dvfs/rails')
policies = [Path('/sys/devices/system/cpu/cpufreq') / f'policy{i}' for i in (0, 4)]
levels = [1794, 1716, 1539, 1352, 1144, 1014, 845, 676, 546, 421]
table = (bus / 'voltage_table').read_text()
mif = dict(zip(levels, map(int, re.search(r'mif_uv (.*)', table)[1].split())))


def read(policy, field):
    return int((policy / ('scaling_' + field + '_freq')).read_text())


def set_limits(policy, low, high):
    limits = [('min', low), ('max', high)]
    if low > read(policy, 'max'):
        limits.reverse()
    for field, value in limits:
        (policy / f'scaling_{field}_freq').write_text(str(value))


def mif_freq():
    auto = (bus / 'mif_auto').read_text()
    if 'error=0' not in auto.split():
        raise RuntimeError(auto)
    return int(re.search(r'\bkhz=(\d+)', auto)[1]) // 1000


def sample(p, index, freq):
    for _ in range(10):
        time.sleep(.1)
        if read(p, 'cur') != freq:
            continue
        a, b, _, _, fault = map(int, rails.read_text().split())
        mhz = mif_freq()
        raw = (bus / 'mif_pmic_state').read_text()
        uv = 300000 + int(re.search(r'buck1_vsel=(\w+)', raw)[1], 16) * 6250
        if mhz != mif_freq() or read(p, 'cur') != freq:
            continue
        print(p.name, freq, (a, b)[index], points[freq], mhz, uv, mif[mhz], fault, flush=True)
        if fault or (a, b)[index] != points[freq] or uv != mif[mhz]:
            raise RuntimeError('PMIC readback mismatch')
        return
    raise RuntimeError('frequency did not settle')


saved = [(read(p, 'min'), read(p, 'max')) for p in policies]
if int(Path('/sys/class/power_supply/battery/capacity').read_text()) <= 20:
    sys.exit('Low battery')
try:
    for p, (low, high) in zip(policies, saved):
        set_limits(p, low, low)
    for index, p in enumerate(policies):
        low, high = saved[index]
        for freq in sorted(map(int, (p / 'scaling_available_frequencies').read_text().split())):
            if not low <= freq <= high:
                continue
            if max(int(t.read_text()) for t in Path('/sys/class/thermal').glob('thermal_zone*/temp')) >= 78000:
                raise RuntimeError('thermal limit')
            set_limits(p, freq, freq)
            sample(p, index, freq)
        set_limits(p, low, low)
finally:
    try:
        set_limits(policies[0], *saved[0])
    finally:
        set_limits(policies[1], *saved[1])
