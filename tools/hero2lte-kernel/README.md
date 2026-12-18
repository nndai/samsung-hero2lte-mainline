# Galaxy S7 edge native kernel

This profile targets the SM-G935F revision 9. It includes the tested RAM map, MMC2, guarded UFS USERDATA access, Mongoose/A53 DVFS, BCM4359 and Samsung wired charging. The S-Boot wrapper accepts a separate gzip initramfs. The native idle driver enables local C2 on all eight cores at boot.

[Ubuntu 24.04 on UFS](ubuntu/README.md) is the default in the Ubuntu BOOT profile. Debian remains available separately.

See the [hardware test suite](test-suite/README.md) for reusable verification and local logs.

## Samsung 4.4 source and credits

The hero2lte hardware port adapts code and board data from the Samsung 4.4
kernel maintained by the [8890q project](https://github.com/8890q/android_kernel_samsung_universal8890),
using [commit `57af758d`](https://github.com/8890q/android_kernel_samsung_universal8890/commit/57af758d2bf2298690bfba532d461ca79d55afc9)
as the reference revision. The thermal cooling levels come from
`exynos8890-herolte_common.dtsi`. The PCIe PHY initialization follows
`pci-exynos.c` and `pci-exynos8890_cal.c`. The Wi-Fi TX flow ordering
follows the firmware acknowledgment sequence in `bcmdhd4361/dhd_pcie.c`.
See the [source notes and tests](test-suite/TEST-CASES.md#nguồn-phần-cứng-của-bản-thử-70c)
for the port adaptations.

## Build

From this checkout, with the AArch64 cross-toolchain available:

```sh
tools/hero2lte-kernel/build.sh /path/to/output
```

The output contains the Image and C2 DTB under `linux/`, plus the installed module tree under `modules/lib/modules/7.3.0-hero2lte/`. The build records its Git commit in `source-commit`. Use matching modules when changing the root filesystem. Debian's UFS selection and microSD fallback are defined in the initramfs.

## Assemble and verify an installer

```sh
TWRP_IMAGE=/path/to/recovery.img tools/hero2lte-kernel/package.sh /path/to/output BASELINE-BOOT.img BASELINE-SHA256 INITRAMFS.cpio.gz G935FXXU8ETI2
```

Supply a full verified BOOT backup from the supported layout and a separately prepared initramfs. The packaging tool checks the DTBH and header, then verifies the BOOT-only installation and rollback using the project TWRP fixture. The installer checks revision 9, the explicitly selected ETI2 or EVG3 bootloader and its matching DTBH, the expected BOOT hash and the written data. The default profile remains G935FXXU8EVG3 if the last argument is omitted. The fixture validates the installer, while hardware operation requires a device boot.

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
and the existing Debian wpa_supplicant and systemd-networkd packages. Install
`debian-wifi/ss7e-wifi-boot.sh` as `/usr/local/sbin/ss7e-wifi-boot`
with mode 0755. If the first PCIe probe fails and the controller is still
unbound, this helper requests a single rebind and waits for the Wi-Fi interface.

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


### Matching the ramdisk and module set

Use a verified full BOOT dump for the phone that will receive the ZIP. To reuse
the Debian UFS and microSD boot behavior, take the gzip ramdisk from the same
known working image and record its SHA-256. From the kernel checkout:

```sh
PYTHONPATH=tools/hero2lte-ram/support python3 -B - "$baseline" "$initramfs" <<'PYTHON'
from pathlib import Path
from sys import argv
from boot_format import boot_prefix, parse_boot
source, output = map(Path, argv[1:])
with output.open("xb") as stream:
    stream.write(parse_boot(boot_prefix(source.read_bytes())).ramdisk)
PYTHON
release=$(cat "$out/linux/include/config/kernel.release")
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O="$out/linux" \
  INSTALL_MOD_PATH="$out/module-stage" INSTALL_MOD_STRIP=1 modules_install
depmod -b "$out/module-stage" "$release"
tar --exclude="lib/modules/$release/build" -C "$out/module-stage" \
  -czf "$out/modules.tar.gz" "lib/modules/$release"
sha256sum "$initramfs" "$out/modules.tar.gz" "$out/"*.zip
```

Here `baseline` is the verified full BOOT dump, `initramfs` is a new output
file, and `out` is the build directory passed to `build.sh`. Extract the
matching module directory onto the Debian root, regenerate its indexes with
`depmod "$release"`, and verify `modinfo -k "$release" -F vermagic xt_nat`
before flashing. A Debian microSD fallback can boot using its built-in
storage and USB drivers. Docker on that root needs its packages and its own
copy of the matching modules.
# hero2lte Wi-Fi PCIe event trial

Samsung donor `57af758d` (drivers/pci/host/pci-exynos.c) clears the ELBI
Link Down pulse at 0x000, enables bit 30 at 0x00c after link training and
queues work to notify its Wi-Fi driver. The hero2lte host uses the same
pulse and emits `SS7E_PCIE_FAULT=link-down` from work context.
The BCM4359 brcmfmac threaded IRQ emits a separate `mailbox` event for
an all-ones response while the endpoint is running. The driver shutdown
path still detaches the endpoint before changing reset or power.

Install `wifi-event-watch.py` separately and point the existing recovery unit
at it. Run one recovery service at a time. The event listener keeps the
three consecutive config read fallback at one-second intervals by default.
It uses the existing, bounded whole-host rebind and ignores duplicate
notifications for 15 seconds after recovery. Lengthen the interval only
after capturing both event paths on hardware.
