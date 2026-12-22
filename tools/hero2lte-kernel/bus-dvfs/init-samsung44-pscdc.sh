#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
export PATH=/bin
busybox --install -s /bin
mount -t devtmpfs devtmpfs /dev
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t configfs configfs /sys/kernel/config
hostname hero2lte-samsung44-ram
# Keep the original vendor drivers for the reference kernel. Do not
# mount storage and use the block-layer read-only flag for any disks.
for disk in /sys/block/sd* /sys/block/mmcblk*; do
	[ -r "$disk/dev" ] || continue
	dev="/dev/${disk##*/}"
	test -b "$dev"
	busybox blockdev --setro "$dev"
	test "$(cat "$disk/ro")" = 1
done
g=/sys/kernel/config/usb_gadget/mif44
mkdir -p "$g"
cd "$g"
echo 0x1d6b > idVendor
echo 0x0104 > idProduct
echo 0x02 > bDeviceClass
mkdir -p strings/0x409 configs/c.1/strings/0x409 functions/acm.usb0
echo SS7E-SAMSUNG44-MIF > strings/0x409/serialnumber
echo 'S7 edge Samsung 4.4 MIF trace' > strings/0x409/product
echo Samsung > strings/0x409/manufacturer
echo 'RAM-only console' > configs/c.1/strings/0x409/configuration
ln -s functions/acm.usb0 configs/c.1/acm.usb0
for udc in /sys/class/udc/*; do
	[ -e "$udc" ] || continue
	echo "${udc##*/}" > UDC && break
done
cd /
while :; do
	if [ -c /dev/ttyGS0 ]; then
		echo 'Samsung 4.4 RAM reference ready' > /dev/ttyGS0
		busybox sh -i </dev/ttyGS0 >/dev/ttyGS0 2>&1
	fi
	sleep 1
done
