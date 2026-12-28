#!/bin/sh
set -eu
umask 077
dir=/etc/ss7e-monitor
install -d -m 0750 -o root -g ss7e-monitor "$dir"
tmp=$(mktemp -d "$dir/.init.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
if [ ! -s "$dir/auth" ]; then
    password=$(openssl rand -hex 16)
    printf 'monitor:%s\n' "$password" > "$tmp/login"
    encoded=$(printf 'monitor:%s' "$password" | base64 -w0)
    printf 'Basic %s\n' "$encoded" > "$tmp/auth"
    install -m 0600 "$tmp/login" "$dir/login"
    install -m 0640 -o root -g ss7e-monitor "$tmp/auth" "$dir/auth"
fi
if [ ! -s "$dir/key.pem" ] || [ ! -s "$dir/cert.pem" ]; then
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 365 \
        -subj /CN=ss7e-ubuntu -addext 'subjectAltName=IP:192.168.77.2,DNS:ss7e-ubuntu,DNS:ss7e-ubuntu.local' \
        -keyout "$tmp/key.pem" -out "$tmp/cert.pem"
    install -m 0640 -o root -g ss7e-monitor "$tmp/key.pem" "$tmp/cert.pem" "$dir/"
fi
