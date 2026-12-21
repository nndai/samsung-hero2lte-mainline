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

## INT vote and physical source readback

The next source revision connects the donor MIF-to-INT minimum table to
a real devfreq PM QoS request. The INT provider owns the request and
verifies its effective clock after updates. The transition client
applies the higher of the two INT floors before taking the shared CPU
transition lock. After a verified MIF downshift it releases the higher
floor. If that release fails, the previous conservative floor remains
in effect. The existing physical MIF self-reference keeps the client
loaded until it returns to the S-Boot boot level.

With the diagnostic module in inspect-only mode, `mif_int_floor_khz`
shows the last successfully applied request. `mif_clock_sources` reads
the hardware ACLK mux selection and status and the PLL lock bit for
each channel. It also reports the TOP bus mux selection and BUS3 PLL
rate. These checks support qualification of the 676, 546 and 421 MHz
levels, whose steady clock uses BUS3. They do not report an effective
RAM frequency from a mux alone.

The physical test still requires the existing isolated boot profile.
Ubuntu with writable UFS and the automatic MIF policy are outside this
build.

## Vth adapter

The non-APM path in 4.4 `s2m_set_vth()` and `sec_reg_update()` uses
regmap update bits with mask 0xff. The adapter now reads before writing
and records whether the value changed. A write still requires independent
uncached readback. The boot record already showed 0x00 at 1794 MHz, so
the register alone cannot establish a working upshift. A mismatch still
stops the trial before the PLL retune. The 1352 to 1539 MHz return
remains unverified.

## RAM-only BUS3 port

This is source and build work. The hardware results above apply to
`1d752a323` only. There is no measured power result for the three new
rows, and the port does not enable automatic scaling on Ubuntu.

| MIF (MHz) | ECT MIF_PLL (kHz) | ECT BUS3_PLL (kHz) | BUCK1 on this handset (µV) |
| ---: | ---: | ---: | ---: |
| 845 | 1690000 | 1872000 | 725000 |
| 676 | 0 | 1352000 | 675000 |
| 546 | 0 | 1092000 | 675000 |
| 421 | 0 | 841750 | 600000 |

The rate and ASV values are from the handset ECT capture in
`stability/mif-ect-replay.json`. The driver reads them from the
bootloader ECT each boot. The 421 MHz label rounds 420.875 MHz.
The 286 and 208 MHz rows stay outside the board limit.

* Samsung 4.4 `pscdc_switch()` and `pscdc_trasition()` retain their
  original FIFO sequence. On entry to or exit from a BUS3 row, phase
  one must select BUS0 at the 528 MHz switch rate on all four channels.
  The adapter checks the one-hot status and gate before disabling the
  shared MIF PLL or asking CCF to retune BUS3. The existing Samsung
  clock provider supplies the PMS table.
* The module holds the gate, BUS3 enable and exclusive rate request
  for the entire low interval. The CPU interlock checks the physical
  TOP mux, PLL settings and gate. The module checks each channel's
  mux, divider fields, SMC timing bank and BUCK1 setting. The switch
  cannot complete from a cached parent rate alone.
* The board-specific part of `s2m_set_ramp_delay()` and
  `s2m_set_voltage_time_sel()` in donor `drivers/regulator/s2mps16.c`
  maps 12000 µV/µs to code 1 and doubles the BUCK1 settling allowance
  for rising voltages. The field at bits 5:4 is shared with BUCK3
  and BUCK6. The port changes the encoder for this group on hero2lte.
  A different readback blocks a trial. Voltage targets still come
  from ASV, including the Samsung CMOS switch offset.

For a future isolated build, use a separate kernel output directory
with `CONFIG_SCSI_UFSHCD` and `CONFIG_BLK_DEV_SD` disabled. The
`--ram-only` option must precede the four positional arguments to
`package-mif-ufs-ro.sh`. It checks the kernel config and sets just the
RAM test DT property. The default packaging profile still requires
read-only UFS and excludes both write windows. Both require the
watchdog and the built-in INT provider. Keep the kernel, module,
initramfs and capture tool at the same revision.

The new `--profile bus3` in `capture-mif-serial.py` requests 19 phases
from 1794 to 421 MHz and back, using adjacent steps only. It holds the
A53 at 442 MHz and M1 at 728 MHz to isolate memory changes. These caps
are specific to the experiment. The upper UFS profile now holds both
clusters within the 1539 MHz interlock caps. The checker requires a
retention check, four source observations, a ramp readback and eight
power samples per phase. With `--require-ufs`, the upper profile must
also report both partition checks at every phase. The new verifier
expects the expanded console format and cannot certify earlier logs.

The Vth guard remains active on the way back up. Qualify the boundary
separately before attempting the full return, and preserve pstore if
the readback fails. The storage-enabled trial still only accepts
1794, 1716 and 1539 MHz.

## CPU-driven upper range

`mif_auto` is off on load. It requires the isolated RAM or read-only
UFS profile. A normal Ubuntu kernel, a conflicting DT profile, writable
UFS or an ongoing manual trial blocks activation. No automatic hardware
run has been performed. The earlier results apply to manual steps.

| Samsung 4.4 donor at 57af758d | Port to 7.3 |
| --- | --- |
| `exynos8890.dtsi` devfreq_mif | Hold 1794 MHz for 40 seconds from activation. Use the 421 MHz board minimum and zero polling. |
| `exynos-devfreq8890.c` and `governor_simpleexynos.c` | With `use_get_dev=false`, the active governor path uses the QoS minimum. |
| `exynos-mp-cpufreq.c` | Combine the two ECT MINLOCK votes. Raise memory before the CPU increase and release the vote after a decrease. |
| `exynos8890_bus_mif.c` | Reuse the INT floor, voltage and clock sequence of the manual client. |

The port aggregates CPU votes inside the sleepable transition notifier.
Linux 7.3 holds a global mutex in device PM QoS updates. A nested INT
request from a MIF device QoS notifier could reacquire it. The vote
spinlock is released before clock and regulator operations. The CPU
driver independently enforces the ceiling of the current MIF level.

Automatic mode limits requests to the three upper rows, walks adjacent
rows and retains the clock handles, register mappings, calibration and
BUCK1 handle for the session. On refusal it stops tracking new requests
and tries to restore 1794 MHz. Errors inside PSCDC still take the
existing emergency restart path. Disabling verifies the boot state
before releasing resources. The reboot callback precedes INT restore.

Use the matching capture tool and ramdisk with `--profile auto`.
Add `--require-ufs` for read-only UFS. Only CPU requests change during
the exercise. The tool checks the boot hold, both CPU policy handoffs,
two unchanged memory requests and the return on disable. Expected
counts are eight stages, eight physical MIF steps, 64 BUCK1 samples,
eight RAM retention checks and 16 direct reads if UFS is present.
This profile makes no power claim for Ubuntu.
