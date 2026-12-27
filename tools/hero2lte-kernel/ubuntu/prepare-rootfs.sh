#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
modules=$(realpath "${1:?usage: prepare-rootfs.sh BUILD_DIR/modules/lib/modules/7.3.0-hero2lte}")
test "$(basename "$modules")" = 7.3.0-hero2lte
test -s "$modules/modules.dep"
test ! -e rootfs
printf '%s  %s\n' a91d5a93010193712d346d761372b7c9db6dfcf093893161c64ca107f05914f2 ubuntu-base.tar.gz | sha256sum -c
if [ ! -d rootfs ]; then
    mkdir rootfs
    tar -xpf ubuntu-base.tar.gz -C rootfs
fi
mount --bind /dev rootfs/dev
mount -t proc proc rootfs/proc
trap 'umount rootfs/proc; umount rootfs/dev' EXIT
cp --dereference /etc/resolv.conf rootfs/etc/resolv.conf
install /usr/bin/qemu-aarch64-static rootfs/usr/bin/
printf '#!/bin/sh\nexit 101\n' > rootfs/usr/sbin/policy-rc.d
chmod 755 rootfs/usr/sbin/policy-rc.d
chroot rootfs /usr/bin/qemu-aarch64-static /usr/bin/apt-get update
chroot rootfs /usr/bin/qemu-aarch64-static /usr/bin/env DEBIAN_FRONTEND=noninteractive \
    apt-get install -y --no-install-recommends systemd-sysv systemd-resolved ca-certificates wpasupplicant iproute2 iw kmod python3
chroot rootfs /usr/bin/qemu-aarch64-static /usr/bin/apt-get clean
unlink rootfs/usr/sbin/policy-rc.d
unlink rootfs/usr/bin/qemu-aarch64-static
install -d rootfs/etc/systemd/system/multi-user.target.wants rootfs/etc/systemd/network rootfs/etc/ss7e
printf 'ss7e-ubuntu\n' > rootfs/etc/hostname
printf 'ss7e-ubuntu2404-v1\n' > rootfs/etc/ss7e-root-id
: > rootfs/etc/machine-id
install -m 0644 ss7e-usb-console.service rootfs/etc/systemd/system/
install -D -m 0644 90-ss7e-server.conf rootfs/etc/systemd/sleep.conf.d/90-ss7e-server.conf
install -m 0644 ss7e-oled-idle.service rootfs/etc/systemd/system/
install -D -m 0644 ../idle-power/ss7e-oled-idle.py rootfs/usr/local/lib/ss7e-oled-idle.py
install -D -m 0644 wifi-phy.conf rootfs/etc/systemd/system/ss7e-wifi-pcie.service.d/phy.conf
install -D -m 0644 ss7e-status-led.py rootfs/usr/local/libexec/ss7e-status-led.py
install -D -m 0644 ss7e-status-led.service rootfs/etc/systemd/system/ss7e-status-led.service
ln -s ../ss7e-status-led.service rootfs/etc/systemd/system/multi-user.target.wants/
install -D -m 0644 wifi-event-recovery.conf \
    rootfs/etc/systemd/system/ss7e-wifi-recovery.service.d/event-watch.conf
ln -s ../ss7e-usb-console.service rootfs/etc/systemd/system/multi-user.target.wants/
ln -s /dev/null rootfs/etc/systemd/system/serial-getty@ttyGS0.service
ln -s /dev/null rootfs/etc/systemd/system/systemd-networkd-wait-online.service
install -d rootfs/usr/lib/modules
install -d rootfs/usr/lib/modules/7.3.0-hero2lte
tar -C "$modules" --exclude=./build --exclude=./source -cf - . |
    tar -C rootfs/usr/lib/modules/7.3.0-hero2lte -xf -
ln -s /run/systemd/resolve/resolv.conf rootfs/etc/resolv.conf.tmp
mv -T rootfs/etc/resolv.conf.tmp rootfs/etc/resolv.conf
systemctl --root="$PWD/rootfs" enable systemd-networkd systemd-resolved ss7e-oled-idle
umount rootfs/proc
umount rootfs/dev
trap - EXIT
rm -f rootfs/dev/null
find rootfs/var/lib/apt/lists -maxdepth 1 -type f -delete
tar --numeric-owner --xattrs -zcpf ubuntu-rootfs.tar.gz -C rootfs .
sha256sum ubuntu-rootfs.tar.gz
