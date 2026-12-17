#!/bin/bash
set -euo pipefail
disk=/dev/sda18
card=/dev/mmcblk0p1
test "$(findmnt -no SOURCE /)" = overlay
grep -Fxq ID=ubuntu /usr/lib/os-release
grep -Fxq PARTNAME=USERDATA /sys/class/block/sda18/uevent
case "$(readlink -f /sys/class/block/sda18)" in
    */155a0000.ufs/*/block/sda/sda18) ;;
    *) exit 1 ;;
esac
test "$(cat /sys/class/block/sda18/start)" = 9703424
test "$(cat /sys/class/block/sda18/size)" = 52748288
test "$(blkid -s UUID -o value "$disk")" = f2f54b79-94ff-41a3-930e-f7705fec25b8
test "$(blkid -s UUID -o value "$card")" = b4ab8a38-8cc1-5354-a1ea-1f60c7993bb0
if findmnt -rn -S "$disk"; then exit 1; fi
stage=$(mktemp -d /run/ubuntu-stage.XXXXXX)
mkdir "$stage/ufs" "$stage/sd"
trap 'sync; umount "$stage/sd"; umount "$stage/ufs"; rmdir "$stage/sd" "$stage/ufs" "$stage"' EXIT
mount -o rw,nodiscard "$disk" "$stage/ufs"
mount -o ro,noload "$card" "$stage/sd"
deb=$stage/ufs/ss7e-debian13
dst=$stage/ufs/ss7e-ubuntu2404
sd=$stage/sd
grep -Fxq ss7e-ufs-debian13-v1 "$deb/etc/ss7e-ufs-root"
test ! -e "$dst"
test ! -L "$dst"
test "$(df -Pk "$stage/ufs" | tail -1 | awk '{print $4}')" -ge 2097152
from=$sd/ss7e-ubuntu2404
grep -Fxq ss7e-ubuntu2404-v1 "$from/etc/ss7e-root-id"
pending=$(mktemp -d "$stage/ufs/.ubuntu-ufs.XXXXXX")
cp -a "$from/." "$pending/"
chmod 0755 "$pending"
install -d "$pending/usr/local/sbin" "$pending/usr/local/lib/ss7e-test" "$pending/etc/ss7e"
install -m 0600 "$deb/etc/ss7e/wifi.conf" "$pending/etc/ss7e/wifi.conf"
install -m 0644 "$sd/ss7e-ubuntu-assets/10-ss7e-wifi.network" "$pending/etc/systemd/network/"
install -m 0644 "$sd"/ss7e-ubuntu-assets/ss7e-wifi*.service "$pending/etc/systemd/system/"
install -m 0755 "$sd/ss7e-ubuntu-assets/ss7e-wifi-boot.sh" "$pending/usr/local/sbin/ss7e-wifi-boot"
install -m 0755 "$sd/ss7e-ubuntu-assets/wifi-link-watch.sh" "$pending/usr/local/sbin/ss7e-wifi-link-watch"
install -m 0755 "$sd/ss7e-ubuntu-assets/device.py" "$pending/usr/local/lib/ss7e-test/device.py"
install -m 0755 "$sd/ss7e-ubuntu-assets/ss7e-ubuntu-provision" "$pending/usr/local/sbin/"
install -m 0644 "$sd/ss7e-ubuntu-assets/udev.deb" "$pending/run-udev.deb"
printf '#!/bin/sh\nexit 101\n' > "$pending/usr/sbin/policy-rc.d"
chmod 0755 "$pending/usr/sbin/policy-rc.d"
chroot "$pending" dpkg -i /run-udev.deb
unlink "$pending/usr/sbin/policy-rc.d"
unlink "$pending/run-udev.deb"
ln -s ../ss7e-wifi.service "$pending/etc/systemd/system/multi-user.target.wants/"
test -s "$pending/usr/lib/modules/$(uname -r)/modules.dep"
cmp "$pending/usr/lib/systemd/systemd" "$from/usr/lib/systemd/systemd"
mv -T "$pending" "$dst"
sync
echo UBUNTU_UFS_STAGED
