# Optional SM-G935F fan at TP7015

Build `CONFIG_SENSORS_HERO2LTE_WPC_FAN=y` or install the corresponding
module. Select `exynos8890-hero2lte-native-full-bus-fan.dtb` only after the
hardware is ready. The normal full-bus DT leaves PWM disabled.

TP7015 is VIB_PWM, Exynos PWM1 on GPD0-5, upstream of the MAX77854.
Use a logic-compatible external open-drain sink stage with an input
pull-down and a shared ground. Supply the fan from its rated external
supply. The fan DT specifies inverted SoC polarity for this stage.
Keep the motor disabled and LDO34 available. This driver never requests
or controls LDO34. The tach lead has no assigned GPIO on this profile.

The driver uses Exynos ADC channel 3 as specified by the hero2lte battery
DT for `adc-wpc-temp`. The same ADC input is also named `adc-chg-temp`
there. ADC4 is named `adc-coil-temp` and is separate. Confirm which
physical sensor is attached and how it tracks the surface to be cooled.

The initial raw ADC lookup comes from Samsung's WPC table. With a
100 kΩ pull-up and a reading of 70 kΩ at 31 °C, an ideal divider whose
pull-up equals the ADC reference predicts roughly 1686/4095. The stock
table interpolates to about 30.6 °C there. This comparison is provisional.
One resistance reading cannot identify the thermistor curve and ADC
scale. Compare against an external thermometer around the intended
operating range. Update `samsung,adc-temperature-table` in the fan DT
if the slope differs. The charging driver's table is unchanged.

Under `/sys/class/hwmon/hwmon*/`, find `name` equal to `ss7e_wpc_fan`.

| Attribute | Meaning |
| --- | --- |
| `temp1_input` | Estimated temperature in millicelsius |
| `temp1_fault` | 1 on ADC error or a raw reading outside the calibration range |
| `temp1_max` | Writable target, 30000–60000. Initial value comes from the DT and defaults to 45000 |
| `temp1_offset` | Writable calibration offset, −10000 to +10000 millicelsius |
| `pwm1` | Applied duty command, 0–255 for 0–100% |

The controller samples once per second and uses a saturated linear
proportional curve. At the default target it commands 0% at and below
35 °C and 100% at and above 43 °C. A sensor failure commands full duty.
The 2 °C margin allows time for the fan and the sensor to respond.
Actual cooling, RPM and the ability to stay under 45 °C depend on the
fan, installation and calibration. Verify the 0% and 100% output states
and the direction of the duty change at the fan connector before use.
Some fans continue running at 0% duty. Runtime sysfs settings return
to their DT defaults at the next probe. Use the DT for persistent
target and curve calibration.

Fan support is entirely in kernel space. Board thermals and the
charging protections keep their own independent limits.
