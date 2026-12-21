# Ubuntu headless multimedia power-off

The Ubuntu/UFS BOOT trial at `1f136bed2` uses
`exynos8890-hero2lte-native-headless-media.dtb`. It keeps the Ubuntu/LVM
initramfs and selects the existing headless DISP0/DISP1 path. It also
uses the previously qualified Samsung 4.4 power-off callbacks for G3D,
MFC, MSCL, AUD, CAM0, CAM1, ISP0 and ISP1. The DT disables the G3D and AUD
clock providers and the AUD pinctrl consumer. The display and media
sequences leave shared regulators at their existing settings.

On hardware the kernel reported DISP0 and DISP1 config/status 0/0 and
confirmed power-off for all eight additional domains. Ubuntu booted from
UFS, the 4 MiB direct UFS read passed, Wi-Fi and Docker were active and
the dashboard answered through Wi-Fi. TWRP verified the BOOT readback
and 13 protected-area hashes. The existing initramfs retains the
microSD fallback. The installed ZIP and matching rollback are at
`deliverables/ubuntu-lvm-work/boot-media-poweroff-ubuntu`.

The S2MPS16 module optionally initializes an empty and disabled ADC
using the Samsung 4.4 mux programming sequence. It uses a no-increment
regmap transaction through the ADC port, confirms the selectors by
readback, and restores the previous mux and ADC control after sampling.
The observed board returned a zero mux again after unloading. The
module remains an on-demand diagnostic.

## Measured output power

Two short samples, 35 seconds each, from distinct boots. USB power was
present, Wi-Fi was connected and INT was set to 400 MHz. Values are
regulator output power. Battery and adapter input power were outside
this comparison.

| Rail | Display only (mW) | Display and media (mW) |
| --- | ---: | ---: |
| MIF | 272.54 | 254.38 |
| Mongoose | 160.40 | 131.94 |
| A53 | 34.63 | 40.90 |
| INT | 122.67 | 100.01 |
| DISPCAM | 42.19 | 21.40 |
| G3D | 84.38 | 86.79 |
| MEM | 69.24 | 69.24 |
| LLDO | 180.49 | 175.85 |
| Total | 966.55 | 880.49 |

The observed total was 86.06 mW lower. Individual CPU and bus rails
also varied across boots. The remaining MIF DVFS ranges require
qualification before using them with the UFS root filesystem.
