#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
export PATH=/bin

mark() {
	printf '<5>hero_mif44-init: %s\n' "$*" > /dev/kmsg
}

# Never let PID 1 exit if a setup step fails.
wait_for_recovery() {
	mark "$*"
	while :; do /bin/busybox sleep 30; done
}

mark "enter"
busybox --install -s /bin || wait_for_recovery "busybox applets failed"
mount -t devtmpfs devtmpfs /dev || wait_for_recovery "devtmpfs failed"
mount -t proc proc /proc || wait_for_recovery "proc failed"
mount -t sysfs sysfs /sys || wait_for_recovery "sysfs failed"
mark "virtual filesystems mounted"
hostname hero2lte-samsung44-ram || wait_for_recovery "hostname failed"

# Failed storage isolation blocks the comparison, but still permits diagnostics.
ready=1
for disk in /sys/block/sd* /sys/block/mmcblk*; do
	[ -r "$disk/dev" ] || continue
	dev="/dev/${disk##*/}"
	if ! test -b "$dev" || ! busybox blockdev --setro "$dev" ||
	   ! test "$(cat "$disk/ro")" = 1; then
		mark "cannot set ${disk##*/} read-only"
		ready=0
	fi
done
if [ "$ready" = 1 ]; then
	touch /probe/storage-ro
fi
mark "storage isolation=$ready"

# This reference runs once per boot and returns to the working recovery.
# Logs remain available through the Samsung last_kmsg path.
waited=0
while [ "$waited" -lt 60 ]; do
	freq="$(cat /sys/class/devfreq/17000010.devfreq_mif/cur_freq 2>/dev/null)"
	if [ -c /dev/i2c-9 ] && [ "${freq:-0}" -gt 0 ] &&
	   [ "$freq" -le 1539000 ]; then
		break
	fi
	sleep 2
	waited=$((waited + 2))
done
mark "comparison start after ${waited}s MIF=${freq:-unknown}"
if /probe/run-comparison.sh >/dev/kmsg 2>&1; then
	mark "comparison PASS"
else
	mark "comparison failed status=$?"
fi
mark "rebooting to recovery"
sleep 2
/probe/reboot-recovery

# The USB console remains available if the reboot request returns.
mkdir -p /sys/kernel/config || wait_for_recovery "configfs mountpoint missing"
mount -t configfs configfs /sys/kernel/config || wait_for_recovery "configfs failed"
mark "configfs mounted"
g=/sys/kernel/config/usb_gadget/mif44
mkdir -p "$g" && cd "$g" || wait_for_recovery "USB gadget setup failed"
echo 0x1d6b > idVendor &&
echo 0x0104 > idProduct &&
echo 0x02 > bDeviceClass &&
mkdir -p strings/0x409 configs/c.1/strings/0x409 functions/acm.usb0 &&
echo SS7E-SAMSUNG44-MIF > strings/0x409/serialnumber &&
echo 'S7 edge Samsung 4.4 MIF trace' > strings/0x409/product &&
echo Samsung > strings/0x409/manufacturer &&
echo 'RAM-only console' > configs/c.1/strings/0x409/configuration &&
ln -s functions/acm.usb0 configs/c.1/acm.usb0 ||
	wait_for_recovery "USB descriptors failed"
mark "USB descriptors ready"
while :; do
	for udc in /sys/class/udc/*; do
		[ -e "$udc" ] || continue
		if echo "${udc##*/}" > UDC; then
			mark "USB bound to ${udc##*/}"
			cd /
			while :; do
				if [ -c /dev/ttyGS0 ]; then
					echo 'Samsung 4.4 RAM reference ready' > /dev/ttyGS0
					busybox sh -i </dev/ttyGS0 >/dev/ttyGS0 2>&1
				fi
				sleep 1
			done
		fi
	done
	sleep 2
done
