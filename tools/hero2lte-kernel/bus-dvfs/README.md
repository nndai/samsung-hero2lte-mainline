# SM-G935F INT and MIF DVFS trials

This external module targets the tested Exynos8890 rev9, ASV version 8 and the
7.3.0-hero2lte build. Nothing installs at boot. The reference is the Samsung
4.4 tree at `57af758d`. These tests keep the stock boot image and UFS root.

## In-tree INT driver

The native configuration enables `CONFIG_EXYNOS8890_HERO2LTE_INT`. This
driver uses the same validated clock and regulator sequence as the lab
module. The powersave governor chooses L10 following Samsung's 40-second boot
PM QoS hold. A PM QoS minimum at 528 MHz raises the domain to L0. The driver
has no utilization sampling because this port has no validated INT event
counter. During suspend preparation and reboot it requests L0.

Use `hero_int.enabled=0` to leave the domain at its boot settings or
`hero_int.scale_voltage=0` to retain the boot voltage. The built-in driver
and the lab module use the same hardware. Use either one per boot.

On the test phone, `test_int_auto.py` checked the initial 528 MHz rate,
the automatic 400 MHz rate, a 528 MHz minimum vote, vote removal and module
unload. All stages kept FSYS at 200 MHz and MIF at 1794 MHz. Wi-Fi stayed
associated, the test read 4096 bytes from UFS, and the boot ID stayed the
same. The three 15-second intervals measured INT at 343.75, 128.39 and
330.00 mW. The built-in Image requires its own boot verification.

## MIF CPU vote observation

The lab module follows Samsung `exynos-mp-cpufreq.c` ordering. It raises a
cluster's simulated minimum request before a CPU increase and lowers it
after a CPU decrease. It takes the higher of the two requests with the
421 MHz device floor. Run `test_mif.py --observe 30` to record 30 seconds
at idle and short bursts on each cluster. In the hardware run the CPU floor
was 421 MHz for 25.53 of 30 seconds and 1794 MHz for 2.16 seconds. The test
recorded 159 floor changes while idle and zero invalid lookups. These are
CPU minimum requests. Memory traffic and other clients can require a
higher point. The observer leaves all four hardware MIF PLLs at 3588 MHz.

## RAM bandwidth and INT boot regression

Build the benchmark once and use the same binary on both boots.

```sh
aarch64-linux-gnu-gcc -O3 -Wall -Wextra -Werror -static ram-bandwidth.c -o ram-bandwidth
sudo python3 -I test_int_boot.py before ./ram-bandwidth > before.json
sudo python3 -I test_int_boot.py after ./ram-bandwidth > after.json
```

Run the first invocation on the baseline and the second after flashing. Keep
external power, Wi-Fi and the CPU governor settings the same. Debugfs must
be mounted. Each stage runs five trials on CPU0 (A53) and five on CPU4 (M1).
The benchmark touches 128 MiB per buffer and reports MiB/s. Read and write
count the buffer bytes. Copy counts the payload bytes once. The benchmark
checks the resulting data and performs no filesystem writes during timing.
Compare medians and check the thermal samples and CPU frequency limits.
With schedutil, normal clock changes and background activity can still
affect the result.

The post-flash test waits for 400 MHz, verifies both INT voltages, FSYS
and all four MIF clocks, and checks PM QoS raise and release. It also
verifies a read from UFS and a Wi-Fi carrier. The result includes the
boot ID, kernel version and benchmark SHA-256.

## INT on hardware

`hero-int` uses the userspace devfreq governor. Inserting the module validates
the boot state. Only an explicit frequency request changes it. Frequency in
sysfs is the effective BUS0/1 rate in Hz. The ECT domain ID has a different
meaning. L10 is labelled 468 MHz and gives 400 MHz BUS0/1. L11 would also
lower FSYS clocks, so this trial stops at L10.

| Hardware | Boot L0 | Trial L10 |
| --- | ---: | ---: |
| BUS0/1 | 528 MHz | 400 MHz |
| FSYS0/1 | 200 MHz | 200 MHz |
| BUCK4 with voltage scaling | 825 mV | 725 mV |
| LDO8 with voltage scaling | 875 mV | 850 mV |
| BUCK5 shared dependency | 675 mV | 675 mV |
| MIF | 1794 MHz | 1794 MHz |

The ECT, fuse and margin handling follows `ect_parser.c`, `S5E8890-asv.c` and
the Samsung SMC interface. The low point includes 25 mV over the 700 mV ASV
entry throughout the test. The regulator order follows `s2mps16.c`. Lower
the clocks before BUCK4 and LDO8, raise LDO8 before BUCK4 and the clocks.
The 29 mux/divider pairs follow the divider, mux and divider ordering of
`pwrcal-dfs.c` through Linux CCF. The MFC mux selects OSC at L10 while its
shared PLL stays locked. The test makes no automatic load-based decisions.

## Reproduce on the same hardware

Use the configured output of the **exact running build** with matching
Module.symvers. From the kernel source root on the build host run

```sh
make -C "$KOUT" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$PWD/tools/hero2lte-kernel/bus-dvfs" modules
make -C "$KOUT" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$PWD/tools/hero2lte-kernel/s2mps16-meter" modules
```

Copy the two modules, `test_mif.py`, `test_int.py` and the meter's `sample.py`
into a private root-owned directory on the phone. Keep external power on.
From that directory, first run the read-only MIF check with debugfs mounted.

```sh
insmod ./hero_bus.ko
python3 -I test_mif.py > mif-replay.json
rmmod hero_bus
```

For a live A/B/A test start with clocks only by omitting `scale_voltage=1`.
Only proceed to voltage scaling after the clock trial passes. The test uses
one sample per second after a four-second settling time for each interval.
Run it locally or under a transient systemd unit that unloads hero_bus on exit.

```sh
insmod ./s2mps16_meter.ko
insmod ./hero_bus.ko scale_voltage=1
python3 -I test_int.py ./sample.py --seconds 25 > int-aba.jsonl
cat /sys/class/devfreq/hero-int/cur_freq
rmmod hero_bus
rmmod s2mps16_meter
```

Expect 528000000 after the test. The Python test restores L0 in a finally
block, and the driver attempts restoration on unload. Check kernel errors
if either fails. A hard lock or power loss can prevent software rollback.

## Idle measurements on hardware

External power connected, Ubuntu on UFS, Wi-Fi associated. The Samsung
S2MPS16 ADC reports BUCK output current. The sampler multiplies by the
corresponding regulator voltage. A1 and A2 are the boot setting before
and after the low setting B.

| Seconds per interval | INT mA A1 / B / A2 | INT mW A1 / B / A2 | Sum of BUCK1–8 mW A1 / B / A2 |
| ---: | --- | --- | --- |
| 30 | 409.90 / 181.77 / 406.25 | 338.16 / 131.78 / 335.16 | 1306.85 / 1023.41 / 1249.29 |
| 35 | 408.04 / 180.80 / 397.77 | 336.63 / 131.08 / 328.16 | 1256.83 / 1094.34 / 1216.34 |
| 25 | 410.00 / 182.50 / 407.50 | 338.25 / 132.31 / 336.19 | 1348.27 / 1029.57 / 1284.93 |

Giving equal weight to each trial and averaging its two baselines, BUCK4
fell from 406.58 to 181.69 mA and from 335.43 to 131.72 mW. The difference
was 203.70 mW (60.7%). The eight-channel average fell from 1277 to 1049 mW.
CPU activity varied, so use the BUCK4 result to attribute the change.
These measurements exclude unmonitored rails and conversion losses. A
battery discharge or external input power measurement is still needed
to evaluate a whole-device target of 1 W.

## MIF replay only

The code uses the device's ECT clocks, PSCDC table, selected 14 x 38 timing
table and ASV voltages. `samsung-pscdc.h` and `samsung-dram.h` adapt
`S5E8890-dfs.c`, `pwrcal-dfs.c`, `S5E8890-drampara.c` and the SFR headers
under `drivers/soc/samsung/pwrcal`. The regulator and INT vote sequence
comes from `drivers/devfreq/exynos/exynos-devfreq8890.c` and
`exynos8890_bus_mif.c`. The clock, Vth, QCH, DRAM and PHY writes in that
path only update an in-memory model. The SFR IDs are logical offsets.

- All 90 ordered pairs from 421 through 1794 MHz ran twice with synthetic
  training disabled and enabled. The busy-PHY injection stopped the switch.
  Actual settle times, memory integrity and training remain unverified.
- 12 A53 and 16 M1 OPPs gave 192 combinations. Only six have a CPU-derived
  floor of 421 MHz after applying the DTS minimum. M1 at 2080 MHz or higher
  requires 1794 MHz MIF. Other clients can require higher floors. The active
  FSYS INT minimum is included separately from the MIF vote.
- All four observed MIF PLL clocks stayed at 3588 MHz throughout the before
  and after checks. No MIF power reduction is claimed.

Before a hardware trial, integrate CPU MINLOCK voting and synchronization
with `drivers/cpufreq/hero2lte.c`. Its current `buses_ok()` requires the
3588 MHz MIF and 1056 MHz BUS PLL rates. Keep that protection until a
coordinated transition is available. Verify real training layout, Vth,
BUS3 consumers, bounded polling and recovery in a RAM-only test image
with UFS writes disabled. Check the vendor fallback at
`S5E8890-drampara.c` lines 1348 and 1488. Both send the MR14 payload to
MR22 before sending the MR22 payload. The replay preserves that sequence
for review. Its presence in the donor does not establish hardware safety.
