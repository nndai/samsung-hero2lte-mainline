# Ubuntu #18 on SM-G935F

The native full-bus build owns L1SS and recovery. The shared driver
headers in drivers/pci/controller/dwc contain the same register sequence
as the earlier trial. Do not load the external trial on #18.

* After brcmfmac enables L1 and CLKREQ, wait 40 seconds, verify the
  control registers, then enable L1.1 and L1.2. Keep L0s disabled.
* Successful TX and RX accounting in brcmfmac drives 100 ms windows.
  At 150 Mbps, suspend ASPM and L1SS. Reapply after a one-second
  hold without another high window. No periodic timer when idle.
* ELBI link-down, all-ones mailbox or an invalid 0xffff TCM index
  request host re-probe in process context. Limit recovery to three
  attempts per boot with 15 s between attempts. Fall back to L1
  until reboot. Silent failures with no event are not periodically
  probed. Userspace still handles WPA association and DHCP.
* To shut down the PHY from USB, use
  `sudo systemctl stop ss7e-wifi-pcie.service`. To restart, use
  `sudo systemctl start ss7e-wifi.service`. Changing networks keeps
  the host available for scans. The old shell watcher runs only on
  earlier BOOT images. Install wifi-phy.conf and wifi-event-recovery.conf
  as shown in ../ubuntu/prepare-rootfs.sh.

Inspect /sys/module/pci_exynos8890_hero/parameters/ for wifi_status,
kernel_recovery, recoveries, failures, switches. Profile 0 is the
baseline, 3 is deep and 4 is high traffic. idle12 is an instantaneous
ELBI sample. It is not a time counter.

On #18 a 40 MiB receive and 24 MiB transmit matched SHA-256, with both
profiles 3 and 4 observed. The power cycle dropped registered PHY clock
users to zero. A 60 ms Link Disable test produced ffff:ffff. Kernel
recovery restored the link within 0.9 s, with no reboot. DHCP returned
36 s after association. Closing a TX flow on disconnect can log a
txstatus timeout, also observed on #15. Long-term power and suspend
remain unqualified.

## Historical #15 external trial

This external module targets the running 7.3 #15 full-bus image and BCM4359
only. It does not modify BOOT or install a service. Keep USB recovery available.
The host's L1SS capability at 0x154 reads 0x280a00. Its support bits are zero.
The endpoint advertises 0x9001f. Do not advertise additional PCI capabilities
or enable powersupersave system-wide to work around this mismatch.

## Samsung 57af758d and Linux 7.3

* Channel 0 already uses the 8890 PHY calibration, the PCS timeout, 26 MHz
  AUX, hardware L1 exit, Q-channel setting 3, Gen1 x1, CLKREQ and no L0s.
  Keep host training and IRQ recovery in pci-exynos8890-hero.c.
* Samsung pci-exynos.c configures DBI 0xb44 to 0xea, LTR max latency
  0x10031003, both T_POWER_ON fields to 0x69 (130 us), and ORs 0x2000
  into the root CTL1. Starting at 0xa00 this results in 0x2a00 (42 us).
  The 8895 SICD path and DHD-specific holds do not apply to 8890.
* The endpoint ignores CM restore bits 0xa00. Linux aspm_calc_l12_info()
  sets this field only on the parent. Keep exact readback on all programmed
  fields including both enable nibbles. The trial uses the donor's LTR
  threshold, not the generic Linux calculated threshold.
* The 4.4 boot hold applies on the first re-power after enumeration.
  Here the trial requires 40 s uptime and an already configured link.
  In modes 2 and 3, above 150 Mbps of aggregate Wi-Fi traffic, inhibit
  L1SS and L1 until traffic drops. This samples counters once a second
  during the bounded trial instead of depending on Samsung Argos.
* PCI core handles ordinary L1 and CLKREQ. Disable L1 before touching
  substates. Disable the endpoint first and enable the root first. Do
  not change ASPM policy or rebind devices manually during a trial.
  Boot with the original kernel if readback cannot be restored.

## Verification

Build against the matching kernel output with ARCH=arm64 and its original
cross compiler. Use a clean external build directory containing Makefile,
hero_l1ss.c and the shared headers, preserving their relative paths. Run the host test with
`cc -Wall -Wextra -Werror test_sequence.c -o /tmp/hero-sequence && /tmp/hero-sequence`.
The test covers transient faults, not a permanently inaccessible device.

Mode 0 reads only. Mode 1 changes timings, mode 2 adds L1.1 and mode 3
requests both L1.1 and L1.2. The module restores the baseline before
insmod returns. Require a healthy Wi-Fi baseline, USB console and watchdog
for each active test. Inspect result, rollback, link errors and data
integrity before advancing. ELBI 0x20 bit 23 samples indicate L1.2 idle.
A successful enable readback alone does not prove entry or power savings.

## SM-G935F #15 run

Channel 48, 5 GHz, 40 MHz, direct WPA2 PC AP. The initial endpoint CM
write returned 0, aborted before enabling L1SS and rolled back. With CM
restore on the root only, measured the following on the same boot.

| Mode | Seconds | L1.2 idle samples | Network check |
| --- | ---: | ---: | --- |
| Timing only | 5 | 0/50 | 6/6 ICMP |
| L1.1 | 5 | 0/50 | 6/6 ICMP |
| L1.2 | 5 | 50/50 | 6/6 ICMP |
| L1.2 with SSH transfers | 10 | 79/100 | 32 MiB RX and 16 MiB TX hashes matched |

One traffic window exceeded 150 Mbps. All four runs returned result=0
and rollback=0. No link-down pulse, network errors or automatic recovery
during the lab runs. No measurement of L1.1 residency, sustained throughput,
battery savings, suspend, reboot with L1SS enabled or extended stability.
A 100 ms sample interval is not an occupancy counter. These observations apply to the trial.
