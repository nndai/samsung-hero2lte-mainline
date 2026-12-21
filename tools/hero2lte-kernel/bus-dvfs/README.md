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
and all four MIF clocks, repeats the RAM test at 528 MHz as a same-boot
control, and checks PM QoS release. It also
verifies a read from UFS and a Wi-Fi carrier. The result includes the
boot ID, kernel version and benchmark SHA-256.

### Hardware result

Both boots used `7.3.0-hero2lte`, schedutil, the same CPU policy limits
and the same benchmark executable. The flash verified BOOT readback and
13 protected hashes. Ubuntu booted from UFS with the existing modules.
The devfreq driver reached 400 MHz, raised to 528 MHz on a minimum vote
and returned to 400 MHz after release. FSYS stayed at 200 MHz and MIF at
1794 MHz in all phases.

| Core | Transfer | Baseline 528 MHz | New 400 MHz | New 528 MHz | New 400 vs baseline |
| --- | --- | ---: | ---: | ---: | ---: |
| CPU0 | read | 2567.01 | 2549.11 | 2577.42 | -0.7% |
| CPU0 | write | 3997.71 | 4002.19 | 4004.87 | 0.1% |
| CPU0 | copy | 2247.92 | 2193.17 | 2212.12 | -2.4% |
| CPU4 | read | 8449.44 | 8538.42 | 8386.45 | 1.1% |
| CPU4 | write | 9066.10 | 9102.98 | 8813.98 | 0.4% |
| CPU4 | copy | 6765.68 | 6747.69 | 6577.91 | -0.3% |

Values are MiB/s medians from five runs per core. CPU0 copy showed the
largest decrease versus the prior boot, at 2.4%. In the same-boot control
CPU0 copy was 0.9% lower at 400 MHz. The highest reported temperature was
57.1 °C in both the baseline and low INT batches and 59.3 °C in the high
INT control. Report small differences as observations from this benchmark.
There was no MIF frequency change.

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

## Full Samsung frequency table regression

The lab reads all 17 INT rows from ECT and validates all 29 mux/divider
fields in each row. The full-level test checks the divider/mux ordering
for all 272 ordered INT row pairs on BUS0, BUS1, FSYS0 and FSYS1. It uses
the source clock rates reported by the currently running kernel. It
checks all 192 CPU OPP pairs against the MIF minimum requests.

The lowest two INT rows, 168 and 127 MHz, are disabled in this phone's
ECT. The live driver uses INT 690 and 468 MHz. The 400 MHz INT row
retains 400 MHz BUS0/1 but drops FSYS0/1 from 200 to 132 MHz.

The MIF model runs all 132 ordered pairs, with and without synthetic
training, for 264 transitions. It checks the busy-PHY failure and
preserves the four actual PLL rates. The 286 and 208 MHz model points
are below the 421 MHz minimum in Samsung's board policy. ECT ASV does
not provide a usable voltage for 208 MHz on this phone. The model uses
the 875 mV entry from Samsung's 4.4 DTS at that point. The value is
never sent to the regulator. The supported live MIF rate is 1794 MHz.

Build the lab module against the running kernel as above. With debugfs
mounted, observe the active driver without claiming INT resources.

```sh
insmod ./hero_bus.ko inspect_only=1
python3 -I test_all_levels.py > dvfs-all-levels.json
rmmod hero_bus
```

The Galaxy S7 edge donor's MIF driver calls its vendor PPMU registration
code. The corresponding `exynos8890_ppmu` implementation is absent in
`57af758d` and the S7 trees inspected. The generic Exynos PPMU driver
requires a confirmed register window, clock source and event selection
before it can measure this board. [Generic Exynos PPMU driver](https://android.googlesource.com/kernel/common/+/f81cbfc4f82a75ca0a2dc181a9c93b88f0e6509d/drivers/devfreq/event/exynos-ppmu.c)

## Adjacent MIF hardware qualification

The first candidate is 1794 to 1716 MHz and back. Both ECT ASV points
are 925 mV. On the running SM-G935F rev9, BUCK1 was 925 mV and Vth
offset read 0x00. Samsung's 4.4 driver changes Vth only when crossing
1539 MHz. Keep the observed setting for an adjacent experiment.

`test_mif_hardware.py` reads the donor's calibration pointer at PMU
offset 0x09a4 and accepts the verified 0x020c7800 window. It reads
ten timing words on each of four SMCs. All 40 words matched the
active ECT row at 1794 MHz. The 1716 and 936 MHz timing words are
from selected ECT rows. Both shadow directions passed with the actual
firmware PHY calibration. The boot configuration had write Vref
disabled, so the donor executes its fallback. Both endpoints and
the 936 MHz intermediate row carry the same MR14 and MR22 payloads
(0x17 and 0x26). The shadow model preserves Samsung's writes and
uses modeled Vth state. The live test only reads the observed Vth.

The M1 maximum must be 1976 MHz for the 1716 MHz trial. The hardware
test temporarily applies this CPU limit and runs a short pinned load.
The test checks the live frequencies against ECT MINLOCK and restores
the original maximum once it finishes.

```sh
insmod ./hero_bus.ko inspect_only=1
python3 -I test_mif_hardware.py > mif-hardware-preflight.json
rmmod hero_bus
```

`hero2lte_mif_transition()` serializes a future MIF provider with both
CPU cluster transitions. The CPU driver checks the M1 cap before a
low-MIF request and rejects M1 OPPs above the qualified ceiling while
MIF is low. The provider must own the PSCDC and CCF transaction and
verify all four PLLs and the active timing bank. The
callback must not acquire cpufreq locks. Its error path must restore the
previous verified point. The lab can call the interlock for a no-change
rehearsal on a kernel containing the new CPU driver. The currently
flashed kernel predates that interlock, so the test reports it separately.

The live qualification covers the boot timing bank, regulator and CPU
limits. The PSCDC sequencer still uses shadow registers. Its physical
switch and recovery path must be qualified in a RAM-only boot before
changing a mounted UFS system. No live MIF power figure is available.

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

## Physical PSCDC RAM test

The results below record successive historical builds. The current
RAM-only BUS3 path, UFS restrictions and outstanding Vth issue are
documented in [MIF qualification](MIF-UFS-QUALIFICATION.md).

The standalone image adds a USB ACM shell and omits UFS, MMC, USB storage,
ATA, NVMe and SCSI disks. Linux must expose the RAM-only DT property and
the storage drivers must be absent before the module accepts a MIF write.
The Windows helper selects the USB device by its VID/PID and, when
available, serial. Do not select an unrelated COM port.

The test holds the M1 limit at 1976 MHz, verifies the CPU interlock,
holds the Samsung watchdog and measures BUCK1 in three eight-sample
intervals. It verifies RAM read/write/copy data at each point. The first
build allowed 1794 to 1716 MHz and back. The hardware backend uses
4.4 SFR windows and PSCDC FIFO ordering. Linux CCF retains PLL references
during the alternate-clock phase. If either phase fails after hardware
writes, the test restarts from the bootloader configuration. The phone
remains in RAM-only mode until BOOT is restored.

On the SM-G935F, the test image reached the shell and verified the CPU
interlock, all four CCF PLL rates and timing tables. The baseline averaged
470.70 mA and 435.40 mW on BUCK1 at 925 mV. The RAM benchmark returned
2266.44 MiB/s read, 2697.93 MiB/s write and 2007.83 MiB/s copy.
The USB link dropped on the first physical downshift, before a 1716 MHz
sample. No new panic record was found. The recovery boot reported reset
reason 7. The preceding build had a pmsg area and lacked a ramoops console
area. The next diagnostic package reserves a console area and logs both
PSCDC triggers, completion, and each PLL retune before touching the PLL.

Ubuntu BOOT was restored and its protected partition hashes matched. On
the normal kernel the module rejected a trial write with storage enabled.

### Shared PLL hardware result

The persistent console recorded successful PSCDC phase 1 at 936 MHz and
failure on the first per-channel PLL rate change. Samsung
`S5E8890-cmu.c` defines one MIF PLL with its common control at CMU TOP
offset 0x1080. The 4.4 PLL driver disables it through that register,
sets the four lock counters to PDIV × 150, programs the common PMS,
enables it and checks all four lock bits. The RAM-only backend now
does the same with bounded polls and checks all four CCF readbacks
before PSCDC phase 2.

A verified module replacement inside the RAM image passed
1794 → 1716 → 1794 MHz. It used the 936 MHz intermediate rate and
held BUCK1 at 925 mV. The test read, wrote and copied 128 MiB per
buffer and validated the data in each phase.

| Phase | BUCK1 mean (mW, 8 samples) | Read (MiB/s) | Write (MiB/s) | Copy (MiB/s) |
| --- | ---: | ---: | ---: | ---: |
| 1794 MHz before | 431.79 | 2267.75 | 2699.04 | 1987.87 |
| 1716 MHz | 363.13 | 2258.80 | 2698.31 | 1972.50 |
| 1794 MHz after | 357.71 | 2280.30 | 2697.87 | 2010.97 |

The two baselines differ by 74.08 mW. This cycle validates the hardware
transition and memory checks. A longer repeated power test with fixed
CPU behavior is needed to quantify a MIF energy saving. These are BUCK1
readings. Ubuntu BOOT was restored with matching protected hashes.

## Seven MIF PLL operating points

The isolated RAM test now takes the seven ECT points with a nonzero
MIF PLL, from 1794 down to 845 MHz. It uses the common PLL operation
from Samsung 4.4, the ECT timing and PSCDC tables, and the existing
ASV parser. The rail sequencing calls the same switch-voltage logic as
the software model. The DDR PHY Q-channel is held during BUCK1 changes.
Vth is set around the 1539 MHz boundary in the vendor order. Two CPU
ceilings protect the 845 MHz floor throughout the sweep. They are
verified against ECT before the callback changes hardware. CPU clock
changes are serialized with both physical MIF phases.

The host capture accepts the `--profile pll` option. It records 13
phases at eight samples per phase. One RAM bandwidth check runs per
phase. The retention test added separately keeps 128 MiB populated
between switches and confirms the same pattern after every switch.
The retention executable passed a standalone QEMU user-mode smoke
test. The first seven-point hardware sweep used the preceding image
with the bandwidth checks.

The 676, 546 and 421 MHz rows use BUS3 as their steady RAM clock.
The Samsung table also lists 286 and 208 MHz, below the board's
421 MHz floor. The 208 MHz row lacks a usable device ASV entry.
The seven-point build rejects all five lower requests before writing
hardware. For the three selectable BUS3 points, the CPU driver needs
to validate the MIF clock's source and effective rate against the
physical mux state after PSCDC changes it. Updating a cached PLL
rate alone would describe the wrong source. The full-range
`test_all_levels.py` exercises the lower transitions in the shadow model.


### Seven-point hardware run

All seven PLL-backed points passed the RAM read, write and copy
checks on the descent. The return leg passed 1014, 1144 and 1352 MHz.
The 1352 to 1539 MHz transition stopped after PSCDC phase 1. The
S2MPS16 Vth operation returned -EIO before the shared PLL was retuned.
The phase markers cannot distinguish an I2C write failure, a read
failure or a differing value. The diagnostic code now records each
of these separately. The hardware test retained its readback check.

| MIF (MHz) | BUCK1 (mV) | Descending mean (mW) | RAM read (MiB/s) |
| ---: | ---: | ---: | ---: |
| 1794 | 925 | 431.79 | 2264.58 |
| 1716 | 925 | 355.91 | 2681.29 |
| 1539 | 900 | 291.80 | 2662.24 |
| 1352 | 862.5 | 245.95 | 2079.31 |
| 1144 | 781.25 | 193.79 | 1856.72 |
| 1014 | 743.75 | 129.28 | 1754.53 |
| 845 | 725 | 110.45 | 1574.18 |

Each power phase used eight samples. The observed BUCK1 difference
between the two endpoints was 321.34 mW. The sweep had no closing
baseline, so this difference is an initial measurement. The complete
cycle and unattended Ubuntu operation remain unqualified.

The boundary-only follow-up passed the retention check at 1352 MHz.
On the upshift, PSCDC phase 1 completed. The I2C write returned
success for Vth 0x04 and an uncached read returned 0x00. The driver
stopped at that point, before retuning the PLL. The same test
read back 0x00 after the 1352 MHz downshift, as expected. There
is no evidence that the high Vth state latched. Samsung's 4.4
sec_reg_update() can use an APM mailbox when it is active and falls
back to regmap otherwise. The port needs to establish the applicable
path for this board before qualifying the full voltage sweep.
