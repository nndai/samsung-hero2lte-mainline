#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
set -eu
cd "$(dirname "$0")"

service=/etc/systemd/system/ss7e-monitor.service
test -x /opt/ss7e-monitor/monitor
grep -Fxq 'BindsTo=ss7e-monitor.socket' "$service"
grep -Fxq 'After=ss7e-monitor.socket' "$service"

install -m 0644 10-ss7e-usb.network /etc/systemd/network/
install -m 0644 ss7e-monitor-usb.socket /etc/systemd/system/
temp=$(mktemp)
trap 'rm -f "$temp"' EXIT
sed -e 's/^BindsTo=ss7e-monitor.socket$/BindsTo=ss7e-monitor-usb.socket/' \
    -e 's/^After=ss7e-monitor.socket$/After=ss7e-monitor-usb.socket/' "$service" > "$temp"
install -m 0644 "$temp" /etc/systemd/system/ss7e-monitor-usb.service
systemd-analyze verify /etc/systemd/system/ss7e-monitor-usb.socket
systemctl daemon-reload
systemctl enable ss7e-monitor-usb.socket
networkctl reload
if [ -e /sys/class/net/usb0 ]; then
    systemctl start ss7e-monitor-usb.socket
fi
