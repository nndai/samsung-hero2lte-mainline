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

All physical transitions still require an isolated boot profile.
Ubuntu with writable UFS remains excluded.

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

The default automatic mode limits requests to the three upper rows, walks adjacent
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

## Crossing 1352 to 1539 MHz

The saved `stability/mif-vth-pstore.log` shows phase one completed at
28.036342 s on the 936 MHz switch clock. The read at 28.043414 s
returned 0x00 after requesting 0x04. The adapter returned -EIO and
requested a restart at 28.049412 s before retuning the PLL. This
establishes the software stop condition. The electrical state of the
selector cannot be inferred from that single read. Even the boot
capture at 1794 MHz showed 0x00.

The 4.4 donor at `57af758d` sets `buck_dvs_on` in
`exynos8890-herolte_common.dtsi`. The memory path has three separate
controls.

| Samsung source | 7.3 adaptation |
| --- | --- |
| `S5E8890-asv.c` → `asv_get_pmic_info()` and `drivers/regulator/s2mps16.c` → `s2m_set_ldo_dvs_control()` | Decode MIF Vthr and delta from the ASV word at 0x101e9010, bits 17:16 and 19:18. Apply the BUCK1 lookup tables {4,3,5,6} and {1,0,2,3} in LDO9_DVS with mask 0xf8. Retain the three low bits. |
| `exynos8890.dtsi` and `exynos8890_bus_mif.c` | BUCK1 supplies vdd_mif and follows the selected ASV voltage. The separate vdd_mem handle is BUCK7. Verify its PMIC, selector and voltage and keep its setting unchanged. |
| `s2m_set_vth()` and `sec_reg_update()` | Both regulator handles resolve to the same S2MPS16 map. The donor updates register 0xff with mask 0xff after phase one up or after phase two down. It checks the update result. The qualification driver additionally requires uncached readback and records the SRAM and memory selectors in pstore. |

The [Linux S2MPS16 register definitions](https://lkml.iu.edu/2509.1/05828.html)
also give 0xff as the Vth offset. They provide no guarantee that
reading 0xff reflects the applied threshold. Keep the mismatch guard
until verified on this PMIC revision.

The new adapter limits SRAM programming to RAM-only trials on the
observed PMIC ID 0x02, SELMIF 0xff and ASV version 8. It applies the
Samsung field before entering the lower range and restores the
boot value at 1794 MHz. The relationship between this missing setup
and the earlier Vth readback still requires hardware evidence.

## Storage-free test profiles

Use a fresh boot and a new file name for each capture. The ACM serial
number is `SS7E-RAM-MIF`. A matching code revision is required for
the new PMIC fields in the capture.

| Capture option | Requested sequence | Evidence required |
| --- | --- | --- |
| `--profile boundary` | 1794 → 1352 → 1539 → 1794 | Both Vth directions, BUCK7 stability, LDO9 ASV and restoration |
| `--profile lower` | 1794 down to 421, then up to 1352 | 16 observations, 15 adjacent changes. End in recovery with the CPU ceilings held. This result never qualifies an upward Vth crossing. |
| `--profile bus3` | All ten board levels down and up | 19 observations and 18 changes, including the Vth crossing |
| `--profile auto-full` | Complete the same manual sweep, then use CPU votes after a 40 second hold | 26 observations, 54 changes, 208 BUCK1 samples. The kernel requires the manual sweep in this module lifetime before accepting `mif_auto=full`. |
| `--previous` | Read the preceding MIF console trail after a restart into the new RAM image | Capture the retained pstore messages before starting another trial. The helper leaves pstore intact. |

If the boundary fails, preserve the log first. Use `lower` to qualify
the low side independently. Keep `auto-full` for a successful
bidirectional boundary. The ordinary `mif_auto=1` and read-only UFS
profile retain the three upper levels. No new physical test or power
measurement is recorded here.

`python3 -B test_mif_capture.py` checks the parser offline using
synthetic logs, including corrupted Vth, LDO9, BUCK7, BUCK1, clock,
switch count and retention records. It opens no serial port.
