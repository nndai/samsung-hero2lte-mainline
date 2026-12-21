# SPDX-License-Identifier: GPL-2.0-only
ccflags-y += -I$(src)/include -include $(src)/compat.h
obj-y += drivers/battery/battery_notifier.o
obj-y += drivers/battery/max77854_charger.o
obj-y += drivers/battery/max77854_fuelgauge.o
obj-y += drivers/battery/sec_adc.o
obj-y += drivers/battery/sec_battery.o
obj-y += drivers/mfd/max77854-irq.o
obj-y += drivers/mfd/max77854.o
ifeq ($(CONFIG_LEDS_CLASS),y)
obj-y += drivers/leds/leds-max77854-rgb.o
endif
obj-y += drivers/staging/samsung/sec_notifier/vbus_notifier.o
obj-y += drivers/muic/muic-core.o
obj-y += drivers/muic/muic_notifier.o
obj-y += drivers/muic/universal/muic_apis.o
obj-y += drivers/muic/universal/muic_coagent.o
obj-y += drivers/muic/universal/muic_debug.o
obj-y += drivers/muic/universal/muic_dt.o
obj-y += drivers/muic/universal/muic_hv_max77854.o
obj-y += drivers/muic/universal/muic_i2c.o
obj-y += drivers/muic/universal/muic_regmap.o
obj-y += drivers/muic/universal/muic_regmap_max77854.o
obj-y += drivers/muic/universal/muic_state.o
obj-y += drivers/muic/universal/muic_sysfs.o
obj-y += drivers/muic/universal/muic_task_max77854.o
obj-y += drivers/muic/universal/muic_usb.o
obj-y += drivers/muic/universal/muic_vps.o
obj-y += compat.o drivers/staging/samsung/sec_batt.o
