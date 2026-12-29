# Mainline Linux for the Samsung Galaxy S7 edge (SM-G935F, hero2lte)

Mainline Linux 7.3 (base `a804c5742bff224d4cb4d25dd383554d598be32b`, the start
of the 7.4 merge window) with the patches that run it on the Exynos 8890
Galaxy S7 edge. This port builds on the kernel [ztOS](https://github.com/homecharlygit/ztOS/tree/samsung-hero2lte)
boots on that phone (`devices/samsung-hero2lte`).

## Ubuntu server profile

The SM-G935F revision 9 runs Ubuntu 24.04 on eight cores with CPU DVFS,
C2 idle, MIF and INT scaling, BCM4359 Wi-Fi, USB Ethernet, wired charging
and the MAX77854 battery gauge. The full-bus DTB powers the display down.
Ubuntu #44 uses ext4 on sda19 and leaves Android USERDATA on sda18.
See the [Ubuntu installation and charge limits](tools/hero2lte-kernel/ubuntu/README.md),
[Web Monitor](tools/hero2lte-kernel/ubuntu/dashboard/README.md) and
[device tests](tools/hero2lte-kernel/ubuntu/ubuntu-tests/README.md).

The notes below describe the original ztOS port. Its build commands
produce a different kernel configuration and DTB from the Ubuntu profile.

## Credits

- The [8890q project](https://github.com/8890q/android_kernel_samsung_universal8890)
  maintains the Samsung 4.4 kernel for Exynos 8890. The Ubuntu port draws on
  [commit `57af758d`](https://github.com/8890q/android_kernel_samsung_universal8890/commit/57af758d2bf2298690bfba532d461ca79d55afc9)
  for CPU thermal limits, PCIe PHY initialization and BCM4359 Wi-Fi transmit
  handling. See the [porting notes](tools/hero2lte-kernel/README.md#samsung-44-source-and-credits).
- **Ivaylo Ivanov**: the Exynos 8890 support series (clocks and PLLs, the
  SoC and Galaxy S7 device trees, the USB DRD PHY, the S2MPS16 PMIC:
  MFD, regulators, clock and RTC, the MCT binding), taken from
  patchwork.kernel.org and rebased onto 7.3.
- **homecharlygit** (ztOS): the S7 edge device tree, the UFS host and PHY,
  the S6SA552 touchscreen driver, the S2MPS16 fixes, the `simpledrm`
  speedups and the DECON video clock driver (60 Hz).
- The boot shim and Samsung boot image tools come from
  [dream2lte-mainline](https://github.com/proshiv85-byte/dream2lte-mainline).

## Original ztOS hardware support

The 4 Cortex-A53 cores (the Mongoose cores stay off), 4 GB of RAM, the
display through S-Boot's framebuffer (`simpledrm`, 1440x2560, 60 Hz: DECON's
video clock is switched to DISP_PLL 30 s after boot, with a panel watchdog), the Mali-T880
MP12 GPU (`panfrost`), the S6SA552 touchscreen, the internal UFS storage
(HS-G3, one lane), microSD, the keys, the S2MPS16 PMIC and RTC, and USB device
mode once the MAX77854 MUIC's switch is closed (ztOS's initramfs does it).

Missing in that original port: CPU and GPU frequency scaling, a full display driver (DECON/DSI
scanout, DCS reads),
brightness, Wi-Fi, Bluetooth, audio, the modem, sensors, the battery gauge,
the cameras.

## Original ztOS build

```sh
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- defconfig hero2lte.config
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- Image modules exynos/exynos8890-hero2lte.dtb
```

`arch/arm64/configs/hero2lte.config` is the phone's config fragment. ztOS adds
`ztos.config` after it (cgroups and the rest systemd needs, and a
`-ztos-hero2lte` version suffix).

S-Boot does not boot an `Image` with a DTB by itself: the kernel is wrapped
in dream2lte-mainline's boot shim (with the 8890's DECON and PMU addresses)
and packed as a Samsung boot image with the stock kernel's DTBH. ztOS's
`devices/samsung-hero2lte/kernel/build-boot.sh` does all of it.

Flashing a kernel like this can leave the phone unable to boot until you
restore it from TWRP or Odin. Do it at your own risk.

## License

GPL-2.0, as Linux (see `COPYING`).
