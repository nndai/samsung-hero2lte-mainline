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
