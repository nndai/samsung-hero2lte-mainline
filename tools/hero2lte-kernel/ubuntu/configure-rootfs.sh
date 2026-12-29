#!/usr/bin/env bash
set -euo pipefail
if (( $# != 3 )); then
    echo "Usage: $0 ROOT MODULES_DIR VERIFIED_COMPONENTS_DIR" >&2
    exit 2
fi
root=$(realpath "$1")
modules=$(realpath "$2")
components=$(realpath "$3")
src=$(cd -- "$(dirname -- "$0")" && pwd)
release=7.3.0-hero2lte
units="$root/etc/systemd/system"
mif=usr/local/lib/ss7e/mif-dvfs
test "$root" != /
grep -Fxq ID=ubuntu "$root/usr/lib/os-release"
test "$(basename "$modules")" = "$release"
test -s "$modules/modules.dep"
(cd "$components/$mif" && sha256sum -c SHA256SUMS)
cmp "$src/mif-dvfs/mif-service.sh" "$components/$mif/mif-service.sh"
led="$components/lib/modules/$release/extra/ss7e_status_led.ko"
for ko in "$led" "$components/$mif/hero_bus.ko"; do
    metadata=$(modinfo -F vermagic "$ko")
    test "${metadata%% *}" = "$release"
done

install -d "$units" "$root/etc/systemd/network" "$root/etc/ss7e" "$root/usr/lib/modules/$release"
printf 'ss7e-ubuntu\n' > "$root/etc/hostname"
printf '127.0.0.1 localhost\n127.0.1.1 ss7e-ubuntu\n::1 localhost ip6-localhost\n' > "$root/etc/hosts"
printf 'ss7e-ubuntu2404-v1\n' > "$root/etc/ss7e-root-id"
: > "$root/etc/machine-id"
ln -sfn /run/systemd/resolve/resolv.conf "$root/etc/resolv.conf"

install -m 0644 "$src/ss7e-usb-console.service" "$units/"
install -D -m 0644 "$src/ss7e-charge-limit.conf" "$root/etc/tmpfiles.d/ss7e-charge-limit.conf"
install -D -m 0644 "$src/90-ss7e-server.conf" "$root/etc/systemd/sleep.conf.d/90-ss7e-server.conf"
install -D -m 0644 "$src/60-ss7e-power-key.conf" "$root/etc/systemd/logind.conf.d/60-ss7e-power-key.conf"
install -D -m 0644 "$src/usb-console-shutdown.conf" "$units/ss7e-usb-console.service.d/20-shutdown.conf"
ln -sfn /dev/null "$units/serial-getty@ttyGS0.service"
ln -sfn /dev/null "$units/systemd-networkd-wait-online.service"

install -m 0644 "$src"/../debian-wifi/ss7e-wifi*.service "$units/"
install -m 0644 "$src/../debian-wifi/10-ss7e-wifi.network" "$root/etc/systemd/network/"
# Advertise the Wi-Fi hostname for SSH clients when DHCP changes the address.
install -d "$root/etc/systemd/resolved.conf.d" "$root/etc/systemd/network/10-ss7e-wifi.network.d"
printf '[Resolve]\nMulticastDNS=yes\n' > "$root/etc/systemd/resolved.conf.d/70-ss7e-mdns.conf"
printf '[Network]\nMulticastDNS=yes\n' > "$root/etc/systemd/network/10-ss7e-wifi.network.d/70-ss7e-mdns.conf"
install -m 0644 "$src/usb-ethernet/10-ss7e-usb.network" "$root/etc/systemd/network/"
install -D -m 0755 "$src/../debian-wifi/ss7e-wifi-boot.sh" "$root/usr/local/sbin/ss7e-wifi-boot"
install -D -m 0755 "$src/../wifi-link-watch.sh" "$root/usr/local/sbin/ss7e-wifi-link-watch"
install -D -m 0644 "$src/wifi-phy.conf" "$units/ss7e-wifi-pcie.service.d/phy.conf"
install -D -m 0644 "$src/wifi-event-recovery.conf" "$units/ss7e-wifi-recovery.service.d/event-watch.conf"

tar -C "$modules" --exclude=./build --exclude=./source -cf - . |
    tar -C "$root/usr/lib/modules/$release" -xf -
install -D -m 0644 "$led" "$root/usr/lib/modules/$release/extra/ss7e_status_led.ko"
depmod -b "$root" -m /usr/lib/modules "$release"
install -d "$root/etc/modules-load.d"
printf 'ss7e_status_led\n' > "$root/etc/modules-load.d/ss7e-status-led.conf"
install -D -m 0755 "$components/usr/local/libexec/ss7e-led-report-systemd" \
    "$root/usr/local/libexec/ss7e-led-report-systemd"
install -m 0644 "$src"/status-led-kernel/ss7e-led-*.service "$units/"
install -D -m 0644 "$components/$mif/hero_bus.ko" "$root/$mif/hero_bus.ko"
install -m 0755 "$src/mif-dvfs/mif-service.sh" "$root/$mif/"
install -m 0644 "$components/$mif/SHA256SUMS" "$root/$mif/"
install -m 0644 "$src/mif-dvfs/ss7e-mif-dvfs.service" "$units/"

monitor="$root/opt/ss7e-monitor"
dashboard="$src/dashboard/native"
install -d "$monitor/dist-native"
install -m 0755 "$components/opt/ss7e-monitor/"{monitor,docker-list,wifi-control} "$monitor/"
cp -R "$components/opt/ss7e-monitor/dist-native/." "$monitor/dist-native/"
test -s "$monitor/dist-native/index.html"
install -D -m 0644 "$dashboard/75-roaming.conf" "$root/etc/systemd/network/10-ss7e-wifi.network.d/75-roaming.conf"
install -D -m 0644 "$dashboard/roaming.conf" "$units/ss7e-wifi.service.d/roaming.conf"
install -m 0644 "$dashboard"/ss7e-*.{service,socket} "$units/"
install -m 0644 "$src/usb-ethernet/ss7e-monitor-usb.socket" "$units/"
sed 's/ss7e-monitor\.socket/ss7e-monitor-usb.socket/g' "$units/ss7e-monitor.service" > "$units/ss7e-monitor-usb.service"
install -m 0644 "$src/ss7e-monitor-init.service" "$src/ss7e-ssh-host-keys.service" "$units/"
for service in ss7e-monitor.service ss7e-monitor-usb.service; do
    install -d "$units/$service.d"
    printf '[Unit]\nRequires=ss7e-monitor-init.service\nAfter=ss7e-monitor-init.service\n' \
        > "$units/$service.d/10-init.conf"
done
install -d "$units/ssh.service.d" "$units/ssh@.service.d"
for service in ssh.service ssh@.service; do
    printf '[Unit]\nRequires=ss7e-ssh-host-keys.service\nAfter=ss7e-ssh-host-keys.service\n' \
        > "$units/$service.d/10-host-keys.conf"
done
install -D -m 0755 "$src/ss7e-monitor-init.sh" "$root/usr/local/libexec/ss7e-monitor-init"

for account in ss7e-monitor ss7e-inventory; do
    useradd --root "$root" --system --user-group --no-create-home --home-dir /nonexistent --shell /usr/sbin/nologin "$account"
done
useradd --root "$root" --create-home --shell /bin/bash ss7e
install -d "$root/etc/ssh/sshd_config.d" "$root/etc/sudoers.d"
printf 'PermitRootLogin no\nPasswordAuthentication no\nKbdInteractiveAuthentication no\n' > "$root/etc/ssh/sshd_config.d/10-ss7e.conf"
printf 'ss7e ALL=(ALL:ALL) NOPASSWD: ALL\n' > "$root/etc/sudoers.d/90-ss7e"
chmod 0440 "$root/etc/sudoers.d/90-ss7e"

# ss7e-wifi owns wlp1s0 and starts its own per-interface supplicant.
systemctl --root="$root" disable docker.service wpa_supplicant.service
systemctl --root="$root" enable systemd-networkd systemd-resolved ssh.socket \
    docker.socket ss7e-usb-console.service ss7e-wifi.service ss7e-mif-dvfs.service \
    ss7e-led-systemd-events.service ss7e-led-shutdown.service \
    ss7e-monitor.socket ss7e-monitor-usb.socket ss7e-docker.socket ss7e-wifi-control.socket
