#!/sbin/sh
set -eu
PATH=/sbin:/system/bin:/system/xbin
disk=/dev/block/mmcblk0p1
stage=/external_sd
[ "$(getprop ro.product.device)" = hero2lte ]
[ "$(getprop ro.boot.hw_rev)" = 9 ]
[ "$(getprop ro.bootloader)" = G935FXXU8ETI2 ]
test "$(cat /sys/class/block/mmcblk0/device/type)" = SD
blkid "$disk" | grep -Fq 'UUID="b4ab8a38-8cc1-5354-a1ea-1f60c7993bb0"'
grep -Fq "$disk $stage ext4 rw," /proc/mounts
src=$stage
dst=$stage/ss7e-ubuntu2404
grep -Fxq hero2lte-debian13-20261212 "$src/etc/ss7e-root-id"
test ! -e "$dst"
pending=$(mktemp -d "$stage/.ubuntu-stage.XXXXXX")
/tmp/ss7e-tools/busybox tar --numeric-owner -xzf /tmp/ubuntu-rootfs.tar.gz -C "$pending"
chmod 0755 "$pending"
grep -Fxq ID=ubuntu "$pending/usr/lib/os-release"
test -x "$pending/usr/lib/systemd/systemd"
mv "$pending" "$dst"
sync
echo "Ubuntu staged in a separate directory on microSD"
