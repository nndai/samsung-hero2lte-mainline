#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

if [[ ${1:-} != --format-verified-userdata ]]; then
    echo "Pass --format-verified-userdata to erase the supported USERDATA partition." >&2
    exit 2
fi

report_stage() {
    printf '%s\n' "$*"
    if [[ -c /dev/pmsg0 ]]; then
        printf 'SS7E_UFS_INSTALL %s\n' "$*" > /dev/pmsg0 || true
    fi
}

userdata=/dev/sda18
sd=/dev/mmcblk0p1
test "$(readlink -f /dev/disk/by-partlabel/USERDATA)" = "$userdata"
case "$(readlink -f /sys/class/block/sda18)" in
    */155a0000.ufs/*/block/sda/sda18) ;;
    *) exit 1 ;;
esac
grep -Fxq 'PARTUUID=52444e41-494f-2044-5553-455244415441' /sys/class/block/sda18/uevent
test "$(cat /sys/class/block/sda18/start)" = 9703424
test "$(cat /sys/class/block/sda18/size)" = 52748288
test "$(cat /sys/class/block/sda18/ro)" = 0
test "$(cat /sys/class/block/sda/ro)" = 1
test "$(cat /sys/class/block/mmcblk0/device/type)" = SD
test "$(blkid -s PARTUUID -o value "$sd")" = ee7e04ff-f5df-56b0-9707-1b3320fc5f00
test "$(blkid -s UUID -o value "$sd")" = b4ab8a38-8cc1-5354-a1ea-1f60c7993bb0
read -r major_minor < /sys/class/block/sda18/dev
if awk -v dev="$major_minor" '$3 == dev { found=1 } END { exit !found }' /proc/self/mountinfo; then
    echo "USERDATA is already mounted." >&2
    exit 1
fi
probe=$(blkid -p -o export "$userdata")
grep -Fxq 'PART_ENTRY_NAME=USERDATA' <<< "$probe"
if grep -q '^TYPE=' <<< "$probe"; then
    echo "USERDATA already contains an identified filesystem." >&2
    exit 1
fi

staged=$(mktemp -d /run/ss7e-ufs.XXXXXX)
src=$staged/sd
dst=$staged/ufs
mkdir "$src" "$dst"
cleanup() {
    if mountpoint -q "$dst"; then umount "$dst"; fi
    if mountpoint -q "$src"; then umount "$src"; fi
    rmdir "$dst" "$src" "$staged"
}
trap cleanup EXIT
mount -t ext4 -o ro,noload "$sd" "$src"
grep -Fxq hero2lte-debian13-20261212 "$src/etc/ss7e-root-id"
grep -Fxq VERSION_CODENAME=trixie "$src/usr/lib/os-release"
test -x "$src/usr/lib/systemd/systemd"
test -s "$src/etc/ss7e/wifi.conf"
test "$(stat -c %a "$src/etc/ss7e/wifi.conf")" = 600
test -L "$src/etc/systemd/system/multi-user.target.wants/ss7e-wifi.service"

report_stage "Formatting verified UFS USERDATA."
mkfs.ext4 -E nodiscard -L SS7E_UFS -U f2f54b79-94ff-41a3-930e-f7705fec25b8 "$userdata"
report_stage "Created ext4 on USERDATA."
mount -t ext4 -o rw,nodiscard "$userdata" "$dst"
dd if=/dev/urandom of="$dst/.ss7e-write-probe" bs=1M count=4 conv=fsync status=none
expected=$(sha256sum "$dst/.ss7e-write-probe")
printf '%s\n' "${expected%% *}" > "$dst/.ss7e-write-probe.sha256"
sync -f "$dst"
umount "$dst"
mount -t ext4 -o ro,noload "$userdata" "$dst"
printf '%s\n' "$expected" | sha256sum -c -
report_stage "Write and readback SHA-256 matched."
umount "$dst"
mount -t ext4 -o rw,nodiscard "$userdata" "$dst"

root=$dst/ss7e-debian13
mkdir "$root"
report_stage "Copying the verified Debian microSD root to USERDATA."
tar --acls --xattrs --xattrs-include='*' --numeric-owner --one-file-system -C "$src" -cpf - . |
    tar --acls --xattrs --xattrs-include='*' --numeric-owner -C "$root" -xpf -
cmp "$src/usr/lib/systemd/systemd" "$root/usr/lib/systemd/systemd"
cmp "$src/etc/ss7e/wifi.conf" "$root/etc/ss7e/wifi.conf"
test "$(stat -c %a "$root/etc/ss7e/wifi.conf")" = 600
test -L "$root/etc/systemd/system/multi-user.target.wants/ss7e-wifi.service"
printf 'ss7e-ufs-debian13-v1\n' > "$root/etc/ss7e-ufs-root"
sync -f "$dst"
umount "$dst"
e2fsck -fn "$userdata"
report_stage "UFS staging complete."
