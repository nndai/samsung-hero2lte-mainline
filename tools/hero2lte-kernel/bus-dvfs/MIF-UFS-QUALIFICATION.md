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

The read-only UFS results above apply to `1d752a323` only. Separate
RAM-only results follow below. These trials leave Ubuntu's memory
policy unchanged.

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
for normal operation. The optional seven-level RAM qualification below
records command completion and readback as separate observations.

The new adapter limits SRAM programming to RAM-only trials on the
observed PMIC ID 0x02, SELMIF 0xff and ASV version 8. It applies the
Samsung field before entering the lower range and restores the
boot value at 1794 MHz.

On `2eb983ee7`, the descent applied LDO9 DVS 0x8e, already equal to
the boot value. Its masked field matched ASV 0x88. On the return from
1352 MHz the temporary 936 MHz step completed. The PMIC update reported
a change, but all six uncached reads returned 0x00 for a request of 0x04.
BUCK7 remained 0x80, LDO9 remained 0xd6 and the separate check passed.
At 34.313808 s the adapter restarted deliberately with -EIO. See
`stability/mif-dvs-boundary-pstore-r2.log`. The repeated reads and
the SRAM setup did not resolve the mismatch. There is no proof of
the actual applied threshold. Keep the upward stop in place.

## Storage-free test profiles

Use a fresh boot and a new file name for each capture. The ACM serial
number is `SS7E-RAM-MIF`. A matching code revision is required for
the new PMIC fields in the capture.

| Capture option | Requested sequence | Evidence required |
| --- | --- | --- |
| `--profile boundary` | 1794 → 1352 → 1539 → 1794 | Both Vth directions, BUCK7 stability, LDO9 ASV and restoration |
| `--profile vth-pll` | 1794 → 1716 → 1539 → 1352 and back | Seven phases, one pair of Vth commands in RAM |
| `--profile auto-pll` | 1794 down to 845 and back, then CPU requests | Twenty phases, 36 changes, three Vth command pairs and 160 BUCK1 samples in RAM |
| `--profile low-pll` | 1794 down to 845, then up to 1352 | 10 observations and 9 changes using the MIF PLL at every steady state |
| `--profile bus3-entry` | 1794 down to 676, then up to 1352 | 12 observations, BUS3 at 1352 MHz, PMS 156/3/0, lock count 450 and both control bits checked |
| `--profile lower` | 1794 down to 421, then up to 1352 | 16 observations, 15 adjacent changes. End in recovery with the CPU ceilings held. This result never qualifies an upward Vth crossing. |
| `--profile bus3` | All ten board levels down and up | 19 observations and 18 changes, including the Vth crossing |
| `--profile auto-full` | Complete the same manual sweep, then use CPU votes after a 40 second hold | 26 observations, 54 changes, 208 BUCK1 samples. The kernel requires the manual sweep in this module lifetime before accepting `mif_auto=full`. |
| `--previous` | Read the preceding MIF console trail after a restart into the new RAM image | Capture the retained pstore messages before starting another trial. The helper leaves pstore intact. |

Preserve pstore before repeating any failure. Run `low-pll` first,
then `bus3-entry`. Reserve `lower` for a verified BUS3 handoff and
`auto-full` for a successful bidirectional boundary and full sweep.
The ordinary `mif_auto=1` and read-only UFS profile retain the three
upper levels. The stop-low profiles reboot into recovery with CPU
limits held at the end of the last 1352 MHz phase.

`python3 -B test_mif_capture.py` checks the parser offline using
synthetic logs, including corrupted Vth, LDO9, BUCK7, BUCK1, clock,
switch count and retention records. It opens no serial port.

## Isolating the boot clock transition

Starting immediately after boot on `337fdefa3` reached 1539 MHz at
37.652791 s. When the 40 s INT boot vote expired, the ISP0 divider
`ACLK_ISP0_ISP0_528` timed out changing to 15 and restoring to 0.
At 49.937114 s the INT floor check refused 1539 → 1352 MHz before
PSCDC phase one. See `stability/mif-dvs-pms-pll-error.log` and
`stability/mif-dvs-pms-pll-prior-r2.log`. This failure is distinct
from the upward Vth restart. The underlying divider timeout needs
further investigation before enabling early automatic transitions.

On a fresh boot, waiting for `/sys/class/devfreq/hero-int/cur_freq`
to reach 400000000 Hz before the first switch allowed the full
`low-pll` sequence to complete. Host tools from `abef49c1b` do this
before launching the test. The matching initramfs guard and extra
INT pstore filters apply to subsequent builds.

## Measured low PLL cycle on 337fdefa3

The log `stability/mif-dvs-pms-low-pll-r2.log` contains ten successful
128 MiB retention checks and 80 BUCK1 samples. CPU ceilings were
442 MHz and 728 MHz. UFS and MMC were compiled out.

| MIF MHz | BUCK1 mV | Downward mean mW | Return mean mW |
| ---: | ---: | ---: | ---: |
| 1794 | 925 | 419.14 | — |
| 1716 | 925 | 330.62 | — |
| 1539 | 900 | 286.52 | — |
| 1352 | 862.5 | 222.36 | 218.99 |
| 1144 | 781.25 | 183.10 | 180.05 |
| 1014 | 743.75 | 108.95 | 114.76 |
| 845 | 725 | 101.95 | turnaround |

The measured endpoint difference is 317.19 mW on BUCK1. The other
rails and total battery draw are outside this measurement.

## First BUS3 handoff

In `stability/mif-dvs-lower-r2-pstore.log`, 845 → 676 MHz completed
the temporary 528 MHz phase. The last record shows phase two starting
with SCI 400 and SMC 338. Some characters in the retained text differ
from the expected log format even on a second read. Treat this as an
uncertain trace. No successful 676 MHz retention check was recorded.

Samsung `S5E8890-cmu.c` identifies BUS3 as PLL14170. In
`S5E8890-pll.c`, `_clk_pll141xx_set_pms()` clears bit 26 and sets bit 5
with PMS, using P × 150 for the lock counter. The boot snapshot shows
0xa1200400 and lock count 600. The generic clock path preserved both
control bits. Commit `2cde7d9c6` selects Samsung's sequence only for
BUS3 on the isolated RAM image and checks both bits and the lock count
before the second PSCDC trigger. This change does not select a different
PLL type for the production or read-only UFS kernels.

On `337fdefa3`, `bus3-entry` passed the seven downward observations
through 845 MHz. After the temporary 528 MHz phase the measured BUS3
control register was 0xa09c0300. M/P/S was 156/3/0 and the PLL lock
bit and counter (450) matched. Bit 26 was clear but bit 5 read zero.
The added comparison deliberately returned -EIO at 132.944353 s before
the second trigger. This run never executed at 676 MHz. It does not
identify the cause of the earlier loss after the second trigger.

The 4.4 driver waits for lock without testing bit 5. A persistent
readback of that bit is an extra diagnostic assumption. The built
7.3 clock object contains the donor write sequence. Prove whether the
specialized setter ran by capturing its input, output and immediate
and post-lock readbacks on the same hardware before relying on the bit.
Keep 676, 546 and 421 MHz out of automatic use until the CLK path,
timing and retention checks pass. No repeat on writable storage.

PC captures in `stability/` are `mif-dvs-pms-entry.log` and
`mif-dvs-pms-entry-pstore-r2.log`. TWRP exposed an empty console
directory. The subsequent RAM boot recovered the preceding trail
via `capture-mif-serial.py LOG --previous`. Its boot state is recorded
in `mif-dvs-pms-final.log`. The rollback in `boot-mif-bus3-pms` restores
the preceding RAM test image `2eb983ee7`. It does not restore Ubuntu.

## Seven MIF PLL levels in RAM

### Samsung 4.4 Vth comparison

TWRP on the same SM-G935F runs `4.4.302-gd61824a1f83f-dirty` and exposes
Samsung's MIF devfreq. The temporary bandwidth request stepped through
1539, 1352, 1539, 1352 and 1539 MHz from a 1014 MHz baseline. Devfreq's
transition table confirmed both directions between 1352 and 1539 MHz.
Closing the request returned MIF to 1014 MHz.

`test-vth44.c` reads the S2MPS16 at the recovery-specific bus 9. It
uses Samsung's single-message Exynos batcher format and checks PMIC
ID 0x02 first. Each of the 30 reads of offset 0xff across the five
observed phases returned 0x00. This matches the 7.3 readback. The test
observes the register and the resulting clock. It does not instrument
the 4.4 driver write or measure the applied analog threshold.
See `stability/mif-vth-samsung44-batcher.log`. BOOT was unchanged.

### Linux 7.3 qualification

This trial uses the RAM kernel `337fdefa3` and a replacement `hero_bus.ko`
from `62041bdbb` built against its exact kernel output. The host loads
the controller and the matching script into volatile RAM after verifying
their SHA-256 hashes. Reboot discards the replacement. The UFS, SD and
BUS3 paths are excluded. The ordinary automatic mode remains limited
to the upper three levels.

The 4.4 donor `57af758d` uses `s2m_set_vth()` and `sec_reg_update()`
after switching to 936 MHz on the way up and after the target switch
on the way down. The donor checks the masked PMIC update result. It
does not require an echo of the requested value. The previous strict
7.3 test restarted on that additional requirement.

The load-time parameter `mif_pll_trial=1` permits one narrowly scoped
observation on SM-G935F. A successful 0x04 update with six zero reads
can proceed only on the 1352 → 1539 MHz step, with an observed zero at
boot, the preceding down command, matching ASV, voltage and rail
checks, and the primary PSCDC phase complete. The driver records this
as `unconfirmed`. It forces the matching 0x00 write on the next descent
so a previously observed zero cannot suppress that write. Unexpected
bytes, transfer errors and clock, rail or timing mismatches still
fail. Successful retention checks cannot establish the physical Vth.

Run from this tools directory on the host with the matched controller,
identified RAM console and a fresh boot. The battery must be charging.
Use a new capture name for each run. The following example uses COM16.

```text
python -B capture-mif-serial.py run.log --port COM16 --controller hero_bus.ko --profile auto-pll
python -B capture-mif-serial.py run.log --profile auto-pll --verify-log
python -B test_mif_capture.py
```

The offline verifier opens no serial port. It checks the recorded
hardware clocks, ASV selectors, PMIC command counts, sample counts,
retention, CPU requests and final restoration. The automatic mode
requires all 12 adjacent manual steps and a pair of Vth commands in the
same module lifetime. The 40 second boot hold precedes CPU-driven
changes. A successful run requests recovery after returning to 1794 MHz.

### SM-G935F hardware result

The physical run `stability/mif-dvs-pll-auto-a.log` passed live capture
with `29f321233` and offline verification with `f83ce4f2c`. The log
SHA-256 is `2070be55178947e1e6e25fc0ebf66801874552e3734cedca6931c185aa353a0e`.
The BOOT hash remained
`1645cea3cbf0d7bafe4f499ba1dbc26604a31b2931754c8850dd54a2f867d4f2`.
The replacement controller hash was
`83d7c28f860846135e5c4a67951576b0d040703fbfdabe8b7285e160ee59f766`.

The first 12 transitions exercised 1794, 1716, 1539, 1352, 1144,
1014 and 845 MHz in descending and ascending order. Next, CPU
requests drove MIF without further manual MIF targets. The last row
is the explicit stop restoring the boot clock.

| A53 MHz | M1 MHz | Observed MIF MHz | Cumulative switches | Mean BUCK1 mW |
| ---: | ---: | ---: | ---: | ---: |
| 442 | 728 | 845 | 18 | 110.45 |
| 1586 | 728 | 1716 | 23 | 346.87 |
| 1586 | 1976 | 1716 | 23 | 350.49 |
| 442 | 1976 | 1716 | 23 | 339.65 |
| 442 | 2080 | 1794 | 24 | 343.26 |
| 442 | 728 | 845 | 30 | 107.62 |
| 442 | 728 | 1794 | 36 | 361.33 |

All 20 retention checks passed with 160 BUCK1 samples. The two CPU
handoffs at 1716 MHz caused no redundant switch. All three upward
Vth commands reported a successful update but six zero reads each.
Both subsequent descents recorded an explicit down write. This confirms
the functional RAM round trip with the donor command semantics only.
The physical Vth, long-term stability, mounted UFS, Ubuntu workloads
and whole-device power remain unverified. Keep this mode opt-in.

### Seven-level qualification with read-only UFS

Commit `2f624a30f` retains the Samsung UFS INT floor of 255 MHz and
enables the seven-level trial only under the existing read-only UFS
device tree and build configuration. Both partition write windows are
disabled. UFS reads use direct I/O into RAM while the filesystem stays
unmounted. At each phase, three 4 MiB samples per partition cover the
start, midpoint and end of SYSTEM and USERDATA.

The machine passed all 36 transitions and all 20 RAM retention checks.
The 114 follow-up reads matched the six baseline SHA-256 samples. The
sample test covers 24 MiB of on-disk locations across the two partitions.
The full capture is `stability/mif-dvs-ufs-seven-auto.log`. Offline
verification checks the offsets, phase sequence and digests against
that run's first reads. Three Vth up commands still read back zero.

The two automatic idle phases at 845 MHz measured 118.94 and 121.78 mW
on BUCK1. Baseline and restored 1794 MHz measured 424.56 and 426.37 mW
on the same rail.

### Ubuntu read-only overlay

Ubuntu 24.04.5 booted with systemd over the verified read-only UFS
logical volume. The six baseline UFS samples matched the RAM boot.
The first Ubuntu image cycled because the existing Wi-Fi startup
helper tried to disable a watchdog compiled with nowayout. The
second overlay masks that helper and its dependent Wi-Fi units.
COM16 responded after fixing line parsing for Bash bracketed paste.
INT was held at 528 MHz on the live test to remove an unrelated
transition from the comparison.

The Ubuntu capture `stability/mif-dvs-ufs-ubuntu-power-r4.log` stopped
before the first MIF step. This kernel exposes `batt_slate_mode` as
0444, so the comparison could not establish a battery-only input over
the USB console. Ubuntu also reported SELMIF 0x00 on two reads, while
the qualified UFS run reported 0xff. Samsung 4.4 writes 0xff during
`s2mps16_pmic_probe()` alongside its board PWREN_MIF sequencing setup.
The current build does not port that setup. The PMIC check needs to
hold before the seven-level profile can be used here. The test now
rejects this state before arming the watchdog. No whole-device energy
comparison or writable Ubuntu qualification was recorded.

### Native Ubuntu PMIC initialization trial

Commit `32752fe3f` adds an opt-in hero2lte device tree for the native
Ubuntu/LVM image. It keeps the memory clock policy at its boot state.
The 24 PWREN_MIF sequence bytes match Samsung 4.4 at `57af758d`,
including the hero2lte BUCK11 branch and the two board LDO values.
The trial verifies each sequence byte before changing SELMIF from
0x00 to 0xff. If SELMIF is already 0xff and the sequence differs,
the probe reports an error and leaves the live sequence alone.

TWRP verified the BOOT readback and 13 protected-area hashes. The
first package reused the base LVM initramfs without the composite USB
setup. A recovery capture showed a systemd poweroff request followed
by a failed kernel poweroff and a panic on PID 1 exit. The excerpt
does not contain the early PMIC probe. See
`stability/mif-selmif-ubuntu-pstore.log`.

The follow-up package `boot-mif-selmif-usb` uses the same kernel and
Ubuntu root with the repository's native ACM/NCM initramfs setup.
Record the PMIC probe line and root filesystem before considering
physical MIF changes. Both packages have matching BOOT rollback ZIPs.

The follow-up passed BOOT readback and 13 protected hash comparisons.
The native Ubuntu boot exposed COM15 and SSH over USB Ethernet. The
root was a writable ext4 LVM volume on UFS. The regulator reported a
verified sequence and SELMIF ff → ff, and the matched inspect-only
module still read ff at 117 seconds. This boot inherited ff, so it
did not exercise writing 00 → ff. Vth continued to read 00 at the boot
frequency. The read-only MIF regression passed with all four PLLs
at 3588 MHz and no hardware transitions. Wi-Fi and Docker became
active after startup. The module was unloaded after verification.

See `stability/mif-dvs-selmif-native-usb-first.log`,
`stability/mif-dvs-selmif-native-regression-r2.log` and
`stability/mif-dvs-selmif-native-final.log`.

### Native Ubuntu with writable UFS

The native test loads the matched MIF controller with explicit
`inspect_only=1 mif_pll_trial=1 mif_ubuntu_trial=1` parameters.
It requires the dedicated hero2lte PMIC device tree, verified Ubuntu
LVM root, writable UFS configuration, SELMIF ff and the hardware
watchdog. It keeps INT fixed at 528 MHz for the battery comparison.
The ordinary boot path does not load the controller or request automatic
MIF. The three BUS3 frequencies remain outside the native test.

Each phase writes and flushes 4 MiB to a dedicated temporary file on the
Ubuntu filesystem. A direct read must match the original RAM buffer.
The file is removed at completion. This checks sampled filesystem I/O
and RAM retention at each steady rate. The test does not run a concurrent
write workload across the clock switching interval.

The trial exposes only the vendor Slate control for the battery test.
The script compares 12 samples at each of three phases with the same
CPU requests. It checks that AC and USB are offline and the battery
reports discharging during each sample, then restores charging.
`run-native-mif.sh` verifies the staged file hashes. The paired power
measurement should be run with the existing network and display state
held constant.

The power-off test DT leaves a single syscon handler at Exynos8890 PMU
offset 0x330c. It clears bit 8 as in Samsung 4.4 `sec_power_off()`.
The legacy node used the older value-only binding encoded as a mask.
The replacement uses a masked update so the other PMU bits are preserved.

The native run passed 36 MIF changes, 20 RAM retention checks, and
20 flush and direct-read comparisons on writable UFS. The three
upward Vth commands still read back zero. See
`stability/mif-native-ubuntu-rw.log`.

The 12-sample medians were 1.545 W at fixed 1794 MHz before the test,
1.383 W in automatic mode at 845 MHz, and 1.532 W at fixed 1794 MHz
afterward. The paired difference was 0.156 W, about 10.1 percent.
Both CPU policies ran at 442 and 728 MHz during power sampling,
INT was held at 528 MHz and Wi-Fi remained connected.

The subsequent `boot-mif-native-cleanoff` BOOT package uses the same
kernel image and removes the duplicate power-off node from its DTB.
TWRP confirmed BOOT readback and all 13 protected-area hashes.
Ubuntu then booted from writable /dev/dm-0, with one syscon power-off
handler, Wi-Fi and Docker active and Slate mode off. A checksum-verified
copy of the optional test runner is installed at
`/usr/local/lib/ss7e/mif-dvfs-trial`.

Start the test manually with
`sudo /usr/local/lib/ss7e/mif-dvfs-trial/run-native-mif.sh`.
Keep the host collecting the output over USB or run it as a transient
systemd service with output redirected to a log, then verify that log
with `capture-mif-serial.py --profile auto-pll --verify-log`.

## Ubuntu RAM and UFS benchmark

The S7 edge ran Ubuntu from writable ext4 on UFS LVM. The RAM
benchmark used the fixed 1794 MHz MIF state and the installed
`ram-bandwidth` tool. Five runs per CPU used 128 MiB buffers and
the normal schedutil CPU governor.

| CPU affinity | Read MiB/s | Write MiB/s | Copy MiB/s |
| --- | ---: | ---: | ---: |
| CPU0 (A53) | 2557.65 | 4000.13 | 2264.29 |
| CPU4 (Mongoose) | 8492.55 | 9026.73 | 6860.07 |

UFS used a 512 MiB ext4 scratch file, direct I/O, and one libaio
job at a time. Each measurement ran for eight seconds after a
one-second ramp. Write jobs flushed at the end.

| Job | QD1 | QD16 |
| --- | ---: | ---: |
| 1 MiB sequential read | 165.27 MiB/s | 220.76 MiB/s |
| 1 MiB sequential write | 51.50 MiB/s | 59.91 MiB/s |
| 4 KiB random read | 889 IOPS | 8743 IOPS |
| 4 KiB random write | 738 IOPS | 673 IOPS |

All eight fio jobs returned zero errors. Sequential write completion
latency at QD16 had a p99 of 826 ms in this run. The full reports are
`stability/dvfs-long-ram-fixed.json` and
`stability/dvfs-long-ufs-fixed.json`.

Random dependent reads over a 64 MiB working set took a median
136.13 ns on CPU0 and 140.70 ns on CPU4 across three trials.
The 64 KiB, 512 KiB and 4 MiB results are also in
`stability/dvfs-long-ram-latency.log`.

### Concurrent UFS and MIF stress

The first attempt stopped at a test assertion that expected 12
adjacent steps per one-way CPU request. The path has six steps.
Its 1117 direct write and read comparisons passed. The corrected
run finished 150 full cycles in 642.73 seconds.

The controller reported 1836 successful MIF steps including setup
and restoration. The kernel trace covered all 1800 steps in the
stress window. Of those, 298 steps overlapped a timed write, flush,
direct read and data comparison interval. The worker completed 3567
one-MiB write and read comparisons. The 35 RAM retention checks and
20 additional filesystem comparisons passed. Vth read back zero on
all 153 upward requests. The captured trace showed no I/O error,
oops, panic or lockup.

The full 128 MiB scratch file matched SHA-256
`4e9b3997373f03892b10886f4cfb18160ce4cc0db73d45a6654209d980b0d545`
after a normal reboot. Ubuntu returned to UFS with Wi-Fi and Docker
active. The test restored fixed 1794 MHz and removed the scratch
data after verification.

The logs under `stability/` are `dvfs-long-mif.log`,
`dvfs-long-ufs-integrity.log`, `dvfs-long-kernel-live.log` and
`dvfs-long-after-reboot.log`. Replay the host checks with
`capture-mif-serial.py --profile auto-pll --verify-log` and
`verify-native-stress.py`.
