# MIF upper-range qualification with read-only UFS

The SM-G935F test uses Samsung 4.4 donor `57af758d`: the Exynos8890
devfreq and PWRCAL sequence, the ECT timing/clock tables, ASV voltages,
the shared MIF PLL, PSCDC and the DDR PHY Q-channel sequencing.
The Linux CPU transition lock serializes both CPU clusters with the
MIF callback. Conservative CPU ceilings are checked against the donor
ECT before the callback can change hardware.

This profile boots into RAM with the UFS driver built in and write
windows for USERDATA and SYSTEM compiled out. The kernel and test
require the read-only UFS profile. The test confirms block devices are
read-only, checks the controller path of both partitions, then compares
direct 4 MiB reads of SYSTEM and USERDATA at every phase. It does not
mount the UFS volumes. A persistent 128 MiB RAM pattern is checked before
and after each transition, and the watchdog covers the physical sequence.

## Hardware result

Build `1d752a323` completed the upper cycle. All ten direct UFS reads
passed hash comparison, all five RAM retention checks passed, and four
PSCDC transitions succeeded. Eight BUCK1 samples were taken at each
level while operating in this RAM qualification profile.

| Stage | MIF MHz | BUCK1 mV | Mean output mW |
| --- | ---: | ---: | ---: |
| Baseline | 1794 | 925 | 422.75 |
| Down | 1716 | 925 | 410.11 |
| Down | 1539 | 900 | 339.26 |
| Up | 1716 | 925 | 402.88 |
| Restored | 1794 | 925 | 429.98 |

The 1539 MHz result was 83.49 to 90.72 mW lower than the two 1794 MHz
phases on BUCK1. This comparison excludes the other power rails and
normal Ubuntu workloads. The TWRP install and rollback both passed BOOT
readback and 13 protected-area hashes.

The three-level qualification does not exercise automatic MIF selection
under Ubuntu or the Vth boundary below 1539 MHz. Samsung places the
INT vote before an upshift and changes it after a downshift. The current
Ubuntu INT floor of 400 MHz meets the donor requirement at all three
upper levels. The full automatic profile must still coordinate actual
INT and both CPU policies and qualify concurrent reads and writes on
the mounted Ubuntu filesystem. At 1352 to 1539 MHz the earlier test
observed a successful Vth I2C write but a 0x00 readback instead of 0x04.
The bypass and lower levels remain outside this trial.

Reproduce with `capture-mif-serial.py LOG --port COM16 --profile upper --require-ufs`
after identifying the physical ACM port. The raw PC log is
`stability/mif-ufs-ro-cycle-com16.log`.
