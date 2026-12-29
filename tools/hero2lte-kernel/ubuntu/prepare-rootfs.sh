#!/usr/bin/env bash
set -euo pipefail

if (( $# != 4 )); then
    echo "Usage: sudo $0 UBUNTU_BASE_TAR MODULES_DIR VERIFIED_COMPONENTS_DIR OUTPUT_DIR" >&2
    exit 2
fi
if (( EUID != 0 )); then
    echo "Run as root to preserve Ubuntu package file ownership and create the chroot." >&2
    exit 1
fi
base=$(realpath "$1")
modules=$(realpath "$2")
components=$(realpath "$3")
out=$(realpath -m "$4")
src=$(cd -- "$(dirname -- "$0")" && pwd)
test ! -e "$out"
test -x "$components/usr/local/libexec/ss7e-led-report-systemd"
printf 'a91d5a93010193712d346d761372b7c9db6dfcf093893161c64ca107f05914f2  %s\n' "$base" |
    sha256sum -c

mkdir -m 0700 "$out"
root="$out/root"
mkdir "$root"
tar --numeric-owner --xattrs -xpf "$base" -C "$root"
if [[ $(uname -m) != aarch64 ]]; then
    test -f /proc/sys/fs/binfmt_misc/qemu-aarch64
    grep -Eq '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-aarch64
fi
chroot "$root" /usr/bin/true

mount --bind /dev "$root/dev"
trap 'umount "$root/dev"' EXIT
mount -t proc proc "$root/proc"
trap 'umount "$root/proc"; umount "$root/dev"' EXIT
install -m 0644 /etc/resolv.conf "$root/etc/resolv.conf"
printf '#!/bin/sh\nexit 101\n' > "$root/usr/sbin/policy-rc.d"
chmod 0755 "$root/usr/sbin/policy-rc.d"
chroot "$root" /usr/bin/apt-get -o Acquire::Retries=2 update
chroot "$root" /usr/bin/env DEBIAN_FRONTEND=noninteractive \
    /usr/bin/apt-get -o Acquire::Retries=2 install -y --no-install-recommends \
        systemd-sysv systemd-resolved udev dbus ca-certificates wpasupplicant iproute2 iw kmod \
        python3 openssh-server sudo openssl libssl3t64 libsystemd0 \
        libjson-c5 libnl-3-200 libnl-genl-3-200 libcurl4t64 docker.io curl
chroot "$root" /usr/bin/dpkg-query -W > "$out/packages.tsv"
chroot "$root" /usr/bin/apt-get clean
umount "$root/proc"
umount "$root/dev"
trap - EXIT
rm -f "$root/usr/sbin/policy-rc.d" "$root/etc/ssh/"ssh_host_* "$root/var/lib/systemd/random-seed"
find "$root/var/lib/apt/lists" -maxdepth 1 -type f -delete

"$src/configure-rootfs.sh" "$root" "$modules" "$components"
tar --numeric-owner --xattrs --acls -zcpf "$out/ubuntu-rootfs.tar.gz" -C "$root" .
(cd "$out" && sha256sum ubuntu-rootfs.tar.gz packages.tsv > SHA256SUMS)
