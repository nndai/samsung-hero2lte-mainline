# S2MPS16 current meter for hero2lte

Temporary diagnostic for the Exynos 8890 S7 edge. Build against the exact
running kernel output with its matching source, configuration and Module.symvers.
The module is never autoloaded. Run from this directory on the build host.

```sh
make -C "$KERNEL_OUT" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$PWD" modules
```

Copy s2mps16_meter.ko and sample.py to the phone. Run on the phone from
their directory. Keep the PMIC driver bound and avoid suspend and other ADC
users during measurement.

```sh
sudo insmod ./s2mps16_meter.ko
python3 sample.py --seconds 45 > idle.jsonl
sudo rmmod s2mps16_meter
```

For a short positive control use --control 0 --seconds 4 or --control 4
before unloading. The sampler reads once per second and reports BUCK ID,
raw count and microamps, regulator microvolts and estimated output mW.
Voltage reads follow the ADC burst, so DVFS transitions can skew individual
samples. No offset calibration or efficiency correction is applied.
Low readings include any sensor offset. Do not sum rail currents as battery
current or interpret the sum of eight output powers as wall power.

## Source and integration

Samsung 4.4 donor 57af758d, drivers/rtc/rtc-sec.c (s2m_adc_read_data,
get_coeff, adc_init), include/linux/mfd/samsung/s2mps16.h and
arch/arm64/boot/dts/exynos8890-herolte_common.dtsi. Reuse the BUCK
coefficients and the 0xcf burst through the existing volatile PMIC regmap.
A read of the selector bank with 0x5f returned 01 through 08 on this
board. Reading from 0x50 instead returned 02 through 08 followed by 00.
Require the existing donor mapping. Only ADC_CTRL2 is written, with the
previous control restored on unload. No writes to the mux data or rails.

## Hardware observations

Ubuntu 24.04, running kernel #12 (diagnostic build), C2 enabled, USB
connected and charging, Wi-Fi associated, display pipeline stopped.
Two idle runs of 45 and 40 seconds on the same boot gave 1219 and 1212 mW
for eight outputs. The latter run used the final module. CPU busy was 0.93%.
The module also built against r4. No r4 flash was performed.

| BUCK | Samsung rail | Mean mA | Mean mW |
| --- | --- | ---: | ---: |
| 1 | MIF | 291.41 | 269.55 |
| 2 | Mongoose | 205.08 | 145.88 |
| 3 | Apollo | 64.06 | 45.05 |
| 4 | INT | 412.11 | 339.99 |
| 5 | DISPCAM | 93.75 | 63.28 |
| 6 | G3D | 145.31 | 87.19 |
| 7 | MEM | 67.19 | 73.91 |
| 8 | LLDO | 144.14 | 187.38 |

A single busy CPU0 raised BUCK3 to 173 mW. A single busy CPU4 raised
BUCK2 to 1307 mW. These test channel assignment, not absolute calibration.
