#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
test "$(hostname)" = ss7e-ubuntu
test "$(uname -m)" = aarch64
ip=$(ip -4 -o addr show dev wlp1s0 scope global | awk 'NR==1{split($4,x,"/");print x[1]}')
test -n "$ip"
for user in ss7e-monitor ss7e-inventory; do
    if ! id "$user" >/dev/null 2>&1; then
        useradd --system --user-group --no-create-home --home-dir /nonexistent --shell /usr/sbin/nologin "$user"
    fi
    test "$(id -u "$user")" != 0
done
dir=/etc/ss7e-monitor
install -d -m 0750 -o root -g ss7e-monitor "$dir"
if ! test -s "$dir/auth"; then
    umask 077
    printf 'Basic %s\n' "$(printf 'monitor:%s' "$(openssl rand -hex 16)" | base64 -w0)" > "$dir/auth"
fi
if ! test -s "$dir/key.pem"; then
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 365 \
      -subj /CN=ss7e-ubuntu -addext "subjectAltName=IP:$ip,IP:192.168.77.2,DNS:ss7e-ubuntu,DNS:ss7e-ubuntu.local" \
      -keyout "$dir/key.pem" -out "$dir/cert.pem"
fi
chown root:ss7e-monitor "$dir"/{auth,key.pem,cert.pem}
chmod 0640 "$dir"/{auth,key.pem,cert.pem}
umask 022
target=/opt/ss7e-monitor
install -d -m 0755 "$target" "$target/dist-native/assets"
for f in monitor docker-list wifi-control; do
    install -m 0755 "$f" "$target/$f.new"
    mv -f "$target/$f.new" "$target/$f"
done
install -m 0644 dist-native/assets/* "$target/dist-native/assets/"
install -m 0644 dist-native/*.svg dist-native/index.html "$target/dist-native/"
install -D -m 0644 75-roaming.conf /etc/systemd/network/10-ss7e-wifi.network.d/75-roaming.conf
install -D -m 0644 roaming.conf /etc/systemd/system/ss7e-wifi.service.d/roaming.conf
install -m 0644 ss7e-*.service ss7e-*.socket /etc/systemd/system/
systemctl daemon-reload
systemctl stop ss7e-monitor.service ss7e-docker.service ss7e-wifi-control.service
systemctl enable ss7e-docker.socket ss7e-monitor.socket
systemctl enable --now ss7e-wifi-control.socket
systemctl restart ss7e-docker.socket ss7e-monitor.socket
echo "Ready https://$ip:8443/"
