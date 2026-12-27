# Ubuntu memory frequency on hero2lte

The BOOT package at `8956f39e2` adds the DT property that allows the
Ubuntu service to enable 845–1794 MHz. Use the module built against the
matching kernel. The release directory includes the BOOT and rollback
ZIPs, module and service files. A BOOT-only installation assumes the
service and module have already been staged on Ubuntu.

Install `hero_bus.ko` and `mif-service.sh` in `/usr/local/lib/ss7e/mif-dvfs`
and create `SHA256SUMS` for both files there. Install the unit in
`/etc/systemd/system` and enable it. The service checks the DT and
Ubuntu root before enabling MIF. It accepts the native ext4 Ubuntu
subdirectory on sda19 (dual boot, UBUNTU) or sda18 (USERDATA) after
checking the root ID, partition label and ext4 error counter. The original
LVM installation remains supported.

On full-bus DTs the service starts at INT OPP 690 and releases its request
to 200 MHz. The UFS floor keeps INT at or above 255 MHz. The seven PLL
rates remain the default. The lower three rates require the BUS3 path and
separate hardware qualification. See [the hardware notes](../../bus-dvfs/FULL-BUS-44.md).

Set `/etc/ss7e-mif-fixed` as an empty file and stop
`ss7e-mif-dvfs.service` to return to fixed 1794 MHz. This stop and module
unload were verified on the phone. The rollback BOOT has no enable
property, so the installed service is also skipped with that image.

## Device power

The 30-sample battery medians were 1.556 W before installation and
1.548 W afterward. With automatic MIF it was at 845 MHz in 24 of 30
observations. The baseline and release differed in effective INT
(400 and 528 MHz) and observed CPU use (2.74 and 4.32 percent).
Treat them as snapshots. The earlier matched 528 MHz comparison
gave 0.156 W lower median draw at 845 MHz.

The separate 35-sample PMIC measurement with external power reported
775.07 mW across BUCK1–8 at 3.14 percent CPU use. The largest mean
outputs were LLDO 165.98 mW, Mongoose 151.52 mW, INT 132.22 mW and
MIF 106.62 mW. The eight rails do not cover the entire board. The
GPU supply showed 84.38 mW during this window. The measurement alone
does not establish activity inside that power domain.

Log files are `stability/mif-release-power-before.jsonl`,
`stability/mif-release-power-after.jsonl` and
`stability/mif-release-power-rails.jsonl`. The ADC module was unloaded
and Slate mode restored to off at the end.

Production keeps successful MIF transitions out of the kernel journal.
The Ubuntu DT can opt into a 400 MHz INT floor with
`samsung,hero2lte-int-400-ubuntu`. The service starts MIF at the verified
528 MHz boot floor before releasing it. With a DT lacking the property,
the service keeps the 528 MHz floor.
The native traffic policy uses separate UFS and Wi-Fi throughput counters
to request 528 MHz. The device tree sets thresholds of 128 and 40 Mbit/s
respectively over 100 ms windows. The temporary request expires 300 ms
after traffic last met a threshold. Samsung's UFS clock vote and Argos
throughput policy are the references, with the thresholds adapted to the
native two-OPP INT driver.
Hardware faults and timing failures still log. Diagnostic tools can
enable transition logs using the `mif_verbose` module parameter.
The previous 10-minute write test used controlled CPU requests.

## CPU memory pressure on the full BUS3 profile

The existing oneshot loader installs hero_bus.ko and arms automatic MIF.
The kernel handles sampling and clock decisions. Rebuild and deploy the
module along with its SHA256SUMS when changing the bus driver. Replacing
only BOOT does not replace the Ubuntu module.

After the 40 second boot hold, a CPU transition can start a delayed
worker if the ECT floor is below 1352 MHz and A53 reaches 1378 MHz or
M1 reaches 1456 MHz. The worker uses non-pinned perf counters on the
busy clusters. Arm event 0x17 counts L2 data cache refills. Multiplying
by 64 bytes gives a pressure estimate, which can include cache-to-cache
traffic and omits writeback traffic. Counter multiplexing and contention
can affect the estimate. The status counts failed counter creations.

The worker waits 24 ms before opening counters. It requests the first
reading 32 ms later and uses 60 ms intervals during steady load. The
actual delay depends on workqueue scheduling. Rates use the measured
running time of each event. At 2048 MB/s the worker requests a
1352 MHz minimum. At least 1280 MB/s renews the 180 ms hold. Losing
eligibility drops the vote at the next sample and frees the counters.
No periodic sample is armed at idle. The vote cannot lower an ECT floor,
change ASV voltage tables or bypass the boot and fault overrides.

Read /sys/module/hero_bus/parameters/mif_pressure as root for the
current estimate and cumulative counters. Mode 0 disables the extra vote,
mode 1 selects automatic operation, and mode 2 sets a diagnostic minimum
of 1352 MHz. The boost field reflects automatic votes only.

Build the test in tools/hero2lte-kernel/bus-dvfs with
`aarch64-linux-gnu-gcc -O2 -pthread -static pressure-copy.c -o pressure-copy`.
On a cool, otherwise idle phone run `sudo sh test-pressure.sh ./pressure-copy`
from the directory containing both files. This temporarily pins A53 to
1586 MHz and M1 to 728 MHz, compares the three modes and restores the
original CPU limits and automatic mode on exit.
