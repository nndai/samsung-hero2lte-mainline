#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
export PATH=/bin:/sbin
/bin/busybox --install -s /bin
mount -t devtmpfs devtmpfs /dev
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t debugfs debugfs /sys/kernel/debug
mount -t pstore pstore /sys/fs/pstore
mount -t configfs configfs /sys/kernel/config
mount -t tmpfs tmpfs /run
hostname hero2lte-mif-ram
echo 6 > /proc/sys/kernel/printk

# Save the previous boot's MIF trail before initializing this trial.
# Keep the original pstore entries and expose only the MIF messages.
for log in /sys/fs/pstore/console-ramoops-*; do
	[ -r "$log" ] || continue
	/bin/busybox grep -aE 'hero_mif:|hero_bus:|hero-int:' "$log" >> /run/previous-mif.log
done

if [ -e /sys/firmware/devicetree/base/samsung,hero2lte-full-bus-dvfs ]; then
	/bin/busybox insmod /probe/hero_bus.ko inspect_only=1 mif_verbose=1 mif_pll_trial=1 mif_bus3_trial=1
else
	/bin/busybox insmod /probe/hero_bus.ko inspect_only=1 mif_verbose=1
fi
/bin/busybox insmod /probe/s2mps16_meter.ko initialize_empty_mux=1

g=/sys/kernel/config/usb_gadget/mif-ram
mkdir -p "$g"
if cd "$g"; then
	echo 0x1d6b > idVendor
	echo 0x0104 > idProduct
	echo 0x02 > bDeviceClass
	mkdir -p strings/0x409 configs/c.1/strings/0x409 functions/acm.usb0
	echo SS7E-RAM-MIF > strings/0x409/serialnumber
	echo 'S7 edge MIF test console' > strings/0x409/product
	echo Samsung > strings/0x409/manufacturer
	echo 'RAM-only console' > configs/c.1/strings/0x409/configuration
	ln -s functions/acm.usb0 configs/c.1/acm.usb0
	for udc in /sys/class/udc/*; do
		[ -e "$udc" ] || continue
		echo "${udc##*/}" > UDC && break
	done
fi
cd /
if [ -r /probe/mif-ubuntu.sh ]; then
	. /probe/mif-ubuntu.sh
fi
echo 'MIF RAM test ready. Use the USB serial console.' > /dev/console
while true; do
	if [ -c /dev/ttyGS0 ]; then
		echo 'MIF RAM test ready. Run sh /probe/mif-cycle.sh' > /dev/ttyGS0
		/bin/busybox sh -i </dev/ttyGS0 >/dev/ttyGS0 2>&1
		sleep 1
	else
		sleep 1
	fi
done
