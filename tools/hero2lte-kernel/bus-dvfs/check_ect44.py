#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Offline review of the S7 edge ECT. No USB, device files or writes."""
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
KERNEL = HERE.parents[2]


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


class Cursor:
    def __init__(self, buf, start=0):
        self.buf = buf
        self.pos = start

    def words(self, n=1):
        data = struct.unpack_from(f'<{n}I', self.buf, self.pos)
        self.pos += n * 4
        return data

    def name(self):
        n, = self.words()
        check(n <= 128 and self.buf[self.pos+n] == 0, 'ECT name')
        data = self.buf[self.pos:self.pos+n].decode()
        self.pos += (n+4) & ~3
        return data

    def table(self, key, root=False):
        start = self.pos
        n = self.words(4 if root else 3)[-1]
        check(n <= 128, 'ECT table length')
        for _ in range(n):
            name, offset = self.name(), self.words()[0]
            if name == key:
                return Cursor(self.buf, start+offset)
        raise ValueError(key)


def firmware(path):
    raw = path.read_bytes()
    for hit in re.finditer(b'PARA', raw):
        p = hit.start()
        if p+16 <= len(raw) and raw[p+4:p+8] == b'005r':
            size = struct.unpack_from('<I', raw, p+8)[0]
            if 16 <= size <= 0x19000 and p+size <= len(raw):
                data = raw[p:p+size]
                if b'TOP_MUX_ACLK_BUS0_528' in data:
                    return data
    raise ValueError('Expected the SM-G935F ECT or its decoded sboot.bin')


def dvfs(buf, key):
    cur = Cursor(buf).table("DVFS", True).table("dvfs_"+key)
    *_, nc, nl = cur.words(6)
    check((nc, nl) == {'int': (59, 17), 'mif': (36, 12)}[key], key)
    names = [cur.name() for _ in range(nc)]
    levels = [cur.words(2) for _ in range(nl)]
    rates = [cur.words(nc) for _ in levels]
    return names, levels, rates


def minlock(buf, key):
    cur = Cursor(buf).table("MINLOCK", True).table("dvfs_"+key)
    n, = cur.words()
    return dict(cur.words(2) for _ in range(n))


def section(path, start, end):
    source = path.read_text()
    i = source.index(start)
    return source[i:source.index(end, i)]


def run_driver(buf, saved):
    """Build the actual parser, PMIC planner and shadow callbacks without MMIO."""
    driver = KERNEL / "drivers/devfreq/hero2lte"
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp/"ect.bin").write_bytes(buf)
        # Calibration and power data are inputs. No Linux device or SMC calls.
        volt = [925000] + [x['uv'] if x['voltage_source'] == 'asv' else 0
                          for x in saved['mif_levels']]
        ivolt = [x['uv'] for x in saved['int_levels']]
        cmu = (KERNEL/"drivers/clk/samsung/clk-exynos8890.c").read_text()
        # Use the real CCF parent order, including the non-divided BUS2 input.
        mhz = {"mout_top_sclk_bus0_pll": 528000, "mout_top_sclk_bus1_pll": 400000,
               "mout_top_sclk_bus2_pll": 336000, "mout_top_sclk_bus3_pll": 468000,
               "mout_top_bus2_pll": 672000, "mout_top_sclk_mfc_pll": 598000,
               "mout_top_sclk_isp_pll": 425750, "oscclk": 26000}
        muxes = re.findall(r'MEMBER\((\w+), 0x', (driver/"members.h").read_text())
        check(len(muxes) == 29, "INT members")
        parents = []
        for index, name in enumerate(muxes):
            item = re.search(r'MEMBER\(' + name + r', (0x\w+), (0x\w+), (\d)\)',
                             (driver/"members.h").read_text())
            for kind, pos in [('MUX', 1), ('DIV', 2)]:
                prefix = 'MOUT' if pos == 1 else 'DOUT'
                entry = cmu.split(f'{kind}(CLK_{prefix}_TOP_{name},')[1].split(')')[0]
                register = re.search(r'CLK_CON_\w+', entry)[0]
                offset = int(re.search(r'#define ' + register + r'\s+(0x\w+)', cmu)[1], 16)
                check(offset == int(item[pos], 16), register)
                bits = re.search(r'\b' + register + r',\s*(\d+),\s*(\d+)', entry)
                check(int(bits[1]) == (12 if pos == 1 else 0), name)
                if pos == 1:
                    check(bits[2] == item[3], name + " mux width")
                check(max(r["pairs"][index][pos-1] for r in saved["int_levels"]) <
                      1 << int(bits[2]), name + " field overflow")
            fields = cmu.split('PNAME(top_mux_' + name.lower() + '_p)')[1].split('};')[0]
            parents.append(re.findall(r'"([^"]+)"', fields))
        for i, row in enumerate(saved["int_levels"]):
            sources = [parents[j][pair[0]] for j, pair in enumerate(row['pairs'])]
            check(('mout_top_sclk_bus3_pll' in sources) == (2 <= i <= 4), "BUS3 share")
        (tmp/"int.inc").write_text(
            "static const unsigned long frequencies[29][8] = {\n" +
            ",\n".join("{" + ",".join(str(mhz[k]*1000) for k in sub) + "}" for sub in parents)
            + "};\n" + section(driver/"int.h", "#define INT_LOW", "static ssize_t bus0_hz_show")
            + section(driver/"int.h", "static int int_target", "static struct devfreq_dev_profile"))
        cpu = section(KERNEL/"drivers/cpufreq/hero2lte.c",
                      "static struct cpufreq_frequency_table points", "static const unsigned int count")
        policies = []
        for rows, count in zip(cpu.split("CPUFREQ_TABLE_END"), (12, 16)):
            rates = re.findall(r"\.frequency = (\d+)", rows)
            check(len(set(rates)) == len(rates) == count, "CPU frequency table")
            policies.append(",".join(rates))
        data = ["static const u32 a53_rates[] = {" + policies[0] + "};",
                "static const u32 m1_rates[] = {" + policies[1] + "};",
                "#define INT_LEVELS 17", '#include "levels.h"',
                "static struct {int error; u32 version, thr, delta, mif[12], interconnect[17];} asv = {" +
                ".mif={" + ",".join(map(str, volt)) + "},.interconnect={" +
                ",".join(map(str, ivolt)) + "}};",
                section(driver/"ect.h", "#define ECT_SIZE", '#include "asv.h"'),
                "#define MEMBER" + (driver/"members.h").read_text().split("#define MEMBER", 1)[1],
                section(driver/"ect.h", "static int check_mif", "static int __init"),
                section(HERE/"hero_bus.c", "#define DEVFREQ_MIF_SWITCH_FREQ_HI", "static int int_levels_get"),
                section(HERE/"hero_bus.c", "static int exynos_mp_cpufreq_parse_minlock", "static int minlock_get"),
                section(HERE/"hero_bus.c", "static int dfs_get_lv", "static int plan_get"),
                section(HERE/"mif.h", "#define MIF_N", "static int replay_get"),
                section(KERNEL/"include/linux/hero2lte-mif.h", "#define HERO2LTE_MIF_BOOT_PLL",
                        "/* PSCDC writes"),
                section(KERNEL/"include/linux/hero2lte-mif.h", "static inline bool hero2lte_mif_has_pll",
                        "/*\n * The caller holds"),
                section(KERNEL/"include/linux/hero2lte-mif.h", "static inline u32 hero2lte_bus_uv",
                        "/* Apply and verify"),
                section(HERE/"mif-live.h", "#define MIF_PLL_LAST", "\n"),
                section(HERE/"mif-live.h", "static unsigned long mif_source_hz(", "\n/*"),
                section(HERE/"mif-live.h", "static bool mif_pll_minlock;", "/* Validate the actual ECT"),
                section(HERE/"mif-auto.h", "#define MIF_UPPER_LAST", "static DEFINE_MUTEX"),
                section(HERE/"mif-auto.h", "static bool auto_boot_hold;", '#include "mif-pressure.h"'),
                section(HERE/"mif-pressure.h", "#define PRESSURE_LEVEL", "static u32 pressure_rate"),
                section(HERE/"mif-auto.h", "struct mif_demand {", "static int mif_auto_move")]
        (tmp/"driver.inc").write_text("\n".join(data))
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-fsanitize=undefined",
                        "-fno-sanitize-recover=all", "-Werror=implicit-function-declaration",
                        "-I", str(tmp), "-I", str(driver), "-I", str(HERE),
                        "-I", str(KERNEL/"include/dt-bindings/clock"),
                        str(HERE/"offline-replay.c"), "-o", str(tmp/"check")], check=True)
        proc = subprocess.run([str(tmp/"check")], cwd=tmp, capture_output=True, text=True)
        check(proc.returncode == 0, proc.stderr + proc.stdout)
        print(proc.stdout.strip())
        for line in proc.stdout.splitlines():
            if line.startswith('CAP '):
                _, khz, a53, m1 = line.split()
                for cpu, cluster in zip([a53, m1], ('little', 'big')):
                    valid = [rate for rate, floor in minlock(buf, cluster).items() if floor <= int(khz)]
                    check(int(cpu) == max(valid) or
                          (int(khz) == 1794000 and int(cpu) == 0xffffffff), line)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("firmware", type=Path)
    ap.add_argument("donor", type=Path)
    ap.add_argument("capture", type=Path)
    args = ap.parse_args()
    buf = firmware(args.firmware)
    saved = json.loads(args.capture.read_text())
    dtsi = (args.donor/"arch/arm64/boot/dts/exynos8890.dtsi").read_text()
    def floors(path):
        table = section(path, 'int_min_table[] = {', '};')
        return list(map(int, re.findall(r'\b\d{6}\b', re.sub(r'/\*.*?\*/', '', table))))

    expected = floors(args.donor/"drivers/devfreq/exynos/exynos8890_bus_mif.c")
    check(len(expected) == 12 and expected == floors(KERNEL/"drivers/devfreq/hero2lte/ect.h"),
          "Samsung MIF to INT QoS")
    for key in ("int", "mif"):
        names, ids, rows = dvfs(buf, key)
        node = dtsi.split(f'devfreq_domain_name = "dvfs_{key}";')[1].split("};")[0]
        opps = list(map(int, node.split('opp_list = <')[1].split('>')[0].split()))
        limits = list(map(int, node.split('freq_info = <')[1].split('>')[0].split()))
        check(opps[1::3] == [k for k, en in ids], '4.4 OPP order')
        print(key, 'levels', ids, 'limits', limits)
        for i, ((khz, enabled), row) in enumerate(zip(ids, rows)):
            check(enabled == int(i < (15 if key == 'int' else 11)), 'ECT enable flag')
            check((limits[4] <= khz <= limits[5]) == (i < (15 if key == 'int' else 10)),
                  '4.4 allowed OPPs')
            if key == 'int':
                values = saved['int_levels'][i]
                check(khz == values['khz'] and enabled == values['enabled'], khz)
                check(row[56] == (598000 if i < 10 else 0), 'MFC')
                check(values['pairs'] == [list(v) for v in zip(row[:28]+row[57:58],
                                                              row[28:56]+row[58:])], i)
            else:
                print(khz, row[0], row[-1], 'cpu caps',
                      [max((cpu for cpu, floor in minlock(buf, cluster).items()
                            if floor <= khz), default=0) for cluster in ('little', 'big')])
    # Samsung exynos_mp_cpufreq_parse_minlock() uses the ECT rows, not
    # the old static DTS fallback. These are the CPU votes in auto-full.
    for cluster, cpu, expected in (('little', 1586000, 1014000),
                                   ('big', 1976000, 1539000),
                                   ('big', 2080000, 1794000)):
        actual = minlock(buf, cluster).get(cpu)
        check(actual == expected, (cluster, cpu, actual, expected))
    run_driver(buf, saved)
    print('PASS firmware/4.4 OPP list and captured INT clocks')


if __name__ == '__main__':
    main()
