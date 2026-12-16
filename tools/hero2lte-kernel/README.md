# Galaxy S7 edge native kernel

This profile targets the SM-G935F revision 9. It combines the tested RAM map, MMC2, guarded UFS USERDATA access, Mongoose/A53 DVFS and BCM4359 support. The S-Boot wrapper accepts a separate gzip initramfs. The kernel keeps Linux's Spectre reporting, with system suspend and deep idle outside this port.

## Build

From this checkout, with the AArch64 cross-toolchain available:

```sh
tools/hero2lte-kernel/build.sh /path/to/output
```

The output contains Image, the hero2lte native DTB and modules under `linux/`. The build records its Git commit in `source-commit`. Use matching modules when changing the root filesystem. Debian's UFS selection and microSD fallback are defined in the initramfs.

## Assemble and verify an installer

```sh
tools/hero2lte-kernel/package.sh /path/to/output BASELINE-BOOT.img BASELINE-SHA256 INITRAMFS.cpio.gz
```

Supply a full verified BOOT backup from the supported layout and a separately prepared initramfs. The packaging tool checks the DTBH and header, then verifies the BOOT-only installation and rollback using the project TWRP fixture. The installer checks revision 9, the validated G935FXXU8EVG3 bootloader, the expected BOOT hash and the written data. Other bootloader or DTBH combinations require independent validation. The fixture validates the installer, while hardware operation requires a device boot.

## Wi-Fi recovery test on SM-G935F

A kernel panic captured during a LAN transfer was traced to an out-of-range
BCM4359 completion index. The driver now rejects the index. A subsequent loss
of PCIe access returned all ones in the endpoint configuration space while
Debian and USB remained responsive. The device tree keeps L1 enabled without
L0s, matching the Samsung 4.4 link configuration. The cause of spontaneous
endpoint loss remains undetermined.

With the native Wi-Fi controller already started and network configuration in
place, the root-only `wifi-link-watch.sh` can be run as a temporary diagnostic.

```sh
systemd-run --unit=ss7e-link-watch --property=RuntimeMaxSec=30min \
  /bin/sh /absolute/path/to/wifi-link-watch.sh
journalctl -u ss7e-link-watch
```

The script checks the controller and BCM4359 IDs before monitoring. It rebinds
the Wi-Fi PCIe host after three consecutive all-ones reads. Each rebind briefly
interrupts Wi-Fi. Run the test while a USB console is available. Network
association and DHCP are handled by the existing Debian services. The script
is opt-in and the transient unit expires or disappears on reboot.

On hardware, a controlled PCIe link loss triggered automatic rebind. Debian
kept the same boot ID, Wi-Fi regained its DHCP lease, and a new 8 MiB transfer
matched the expected SHA-256 on retry. In a separate access-point restart test,
the phone regained its DHCP lease in 45 seconds from link loss without a PCIe
rebind, and a 2 MiB transfer matched SHA-256. Startup after a phone reboot and
automatic recovery from spontaneous endpoint loss remain unverified.

## Enable Wi-Fi and recovery at Debian boot

The units in `debian-wifi/` use the native initramfs helper
`/usr/local/sbin/ss7e-wifi-start`, the predictable interface name `wlp1s0`,
and the existing Debian wpa_supplicant and systemd-networkd packages.

Install the three `.service` files in `/etc/systemd/system/`, the `.network`
file in `/etc/systemd/network/`, and `wifi-link-watch.sh` as
`/usr/local/sbin/ss7e-wifi-link-watch` with mode 0755. Provision the
wpa_supplicant configuration in `/etc/ss7e/wifi.conf` with mode 0600 and
`ctrl_interface=/run/wpa_supplicant`. Enable `ss7e-wifi.service`. This unit
starts the PCIe helper, DHCP and recovery monitor. The monitor stays active
after boot and has a three-attempt limit for each service run.

For a microSD boot that uses a volatile overlay, install these files onto the
persistent Debian filesystem while that filesystem is offline. Enable the
unit using `systemctl --root=/path/to/rootfs enable ss7e-wifi.service`, or
create the corresponding symlink in `multi-user.target.wants/`. Keep Wi-Fi
credentials local to the device.

## Debian 13 on UFS USERDATA

The existing native initramfs can boot the Debian root from
`/dev/sda18[/ss7e-debian13]`. It checks the UFS controller, partition geometry,
ext4 UUID and root marker before mounting the filesystem writable. If the
checks fail, it tries the original microSD root.

`install-debian-userdata.sh --format-verified-userdata` is a provisioning
tool for this verified SM-G935F layout. Run it as root while booted from the
matching microSD. This formats USERDATA and requires consent to erase that
partition. It rejects an identified filesystem, mounts the microSD read-only,
verifies a test file after a read-only remount, and stages the Debian root
and its existing Wi-Fi configuration before adding the UFS marker. Keep the
microSD inserted for fallback.

On the current native kernel, USERDATA passed readback and an offline ext4
check. Debian booted from UFS with systemd and automatically rejoined the test
Wi-Fi. A 2 MiB transfer matched SHA-256. Temporarily renaming the UFS marker
booted the original microSD with Wi-Fi, and both test files were still readable
from USERDATA. Restoring the marker selects UFS again. BOOT, RECOVERY and the
two small boot LUNs retained their hashes during the test.
