# SPDX-License-Identifier: GPL-2.0-only
# Sourced by the test initramfs after the storage and USB devices are ready.
boot_ubuntu_overlay() {
	test -e /sys/firmware/devicetree/base/samsung,hero2lte-mif-ufs-ro-test || return 1
	test ! -e /sys/block/mmcblk0 || return 1
	for part in sda14 sda18; do
		case "$(readlink -f "/sys/class/block/$part")" in
			*/155a0000.ufs/*/block/sda/"$part") ;;
			*) return 1 ;;
		esac
		test "$(cat "/sys/class/block/$part/ro")" = 1 || return 1
	done
	test "$(cat /sys/class/block/sda/ro)" = 1 || return 1
	# Hold INT at the donor boot point for all three power phases.
	# The existing CCF verification still checks the applied INT rate.
	printf '528000000\n' > /sys/class/devfreq/hero-int/min_freq || return 1
	test "$(cat /sys/class/devfreq/hero-int/min_freq)" = 528000000 || return 1
	mkdir -p /etc/lvm /lower /writable /newroot || return 1
	/lvm-root/ld-linux-aarch64.so.1 --library-path /lvm-root /lvm-root/lvm \
		vgchange --sysinit -ay --activationmode complete --devices /dev/sda14,/dev/sda18 \
		--config 'devices { use_devicesfile=0 } activation { udev_sync=0 udev_rules=0 monitoring=0 read_only_volume_list=["ss7e-ufs/ubuntu"] }' \
		ss7e-ufs || return 1
	for dm in /sys/block/dm-*; do
		test "$(cat "$dm/dm/name")" = ss7e--ufs-ubuntu || continue
		test "$(cat "$dm/ro")" = 1 || return 1
		mount -t ext4 -o ro,noload "/dev/${dm##*/}" /lower || return 1
		break
	done
	test "$(cat /lower/etc/ss7e-lvm-root)" = ss7e-ufs-ubuntu-v1 || return 1
	grep -Fxq ID=ubuntu /lower/usr/lib/os-release || return 1
	mount -t tmpfs -o mode=0755,size=768m tmpfs /writable || return 1
	mkdir /writable/upper /writable/work || return 1
	mount -t overlay -o lowerdir=/lower,upperdir=/writable/upper,workdir=/writable/work overlay /newroot || return 1
	: > /newroot/etc/fstab
	mkdir -p /newroot/probe || return 1
	cp -a /probe/. /newroot/probe/ || return 1
	printf '%s\n' ss7e-ubuntu-overlay > /newroot/probe/ufs-ubuntu-overlay || return 1
	test -r /newroot/etc/systemd/system/ss7e-usb-console.service || return 1
	mkdir -p /newroot/etc/systemd/system/multi-user.target.wants || return 1
	# ss7e-wifi-pcie opens and tries to disable the same nowayout watchdog.
	# Keep the board offline and reserve the watchdog for the MIF test.
	for unit in ss7e-wifi-pcie ss7e-wifi ss7e-wifi-recovery; do
		ln -sf /dev/null "/newroot/etc/systemd/system/$unit.service" || return 1
	done
	ln -sf ../ss7e-usb-console.service /newroot/etc/systemd/system/multi-user.target.wants/ss7e-usb-console.service || return 1
	for fs in dev proc sys run; do
		mount --move "/$fs" "/newroot/$fs" || exec /probe/reboot-recovery
	done
	exec switch_root /newroot /usr/lib/systemd/systemd
}

boot_ubuntu_overlay || echo 'Ubuntu read-only overlay initialization failed' > /dev/kmsg
