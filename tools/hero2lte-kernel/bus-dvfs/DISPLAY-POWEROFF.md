# Hero2lte headless display power-off

The dedicated Ubuntu/UFS trial is based on the running INT kernel
`8da4845b8`. Build the usual Ubuntu kernel with
`CONFIG_EXYNOS8890_HERO2LTE_IDLE=y`, choose
`exynos8890-hero2lte-native-headless-display.dtb` in `runtime-dtb`,
and package with the existing Ubuntu/LVM initramfs and an exact live
BOOT baseline using `tools/hero2lte-kernel/package.sh`.

The DTB disables simplefb, the panel handoff and both display clock
providers. The driver blanks and sleeps the S6E3HF4, then checks ULPS
and DECON stop. It follows Samsung donor `57af758d` in
`s6e3hf4_s6e3ha5_wqhd_lcd_ctrl.c` and
`dsim_reg_8890.c` for the normal panel exit and DSIM clock, lane
and reset sequence. The DISP1 and DISP0 Q-channel, mux, and PMU writes
are the off callbacks from `S5E8890-pmu.c` and `pwrcal-pmu.c`.
DISP1 is powered off first, as the child in the Samsung DT.
BUCK5 and other shared rail policies are left in place.

The first trial reached panel sleep, ULPS and DECON stop but timed out
awaiting PMU acknowledgement. With the remaining Samsung DSIM shutdown
steps in `1fcafcc66`, the device reported both PMU config and status
as zero, booted Ubuntu from UFS LVM and brought up Wi-Fi and Docker.
The BOOT readback and 13 protected-area hashes passed. microSD fallback
uses the original initramfs. The separately qualified multimedia RAM
trial runs on `hero2lte/s2mps16-meter`. This Ubuntu trial isolates display
shutdown. Long-duration stability is still being observed.

Run `verify-display-poweroff.py HOST --known-hosts FILE --log FILE`
to capture the boot ID, UFS root, Wi-Fi state, Docker state and kernel
messages again. The local live log is
`stability/display-poweroff-r2-boot.log`. The paired TWRP install and
rollback ZIPs are in `deliverables/ubuntu-lvm-work/boot-disp-poweroff-r2`.
