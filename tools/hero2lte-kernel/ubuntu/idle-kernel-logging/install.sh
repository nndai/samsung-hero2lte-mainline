#!/bin/sh
set -eu

here=$(dirname "$(realpath "$0")")
target=/usr/local/libexec/ss7e-kernel-log.py
override=/etc/systemd/system/ss7e-kernel-log.timer.d/60-idle.conf
backup=/var/lib/ss7e-kernel-log-rollback

systemctl stop ss7e-kernel-log.timer
install -d -m 0700 "$backup"
if [ ! -e "$backup/ss7e-kernel-log.py" ]; then
	install -m 0644 "$target" "$backup/ss7e-kernel-log.py"
	if [ -f "$override" ]; then
		install -m 0644 "$override" "$backup/60-idle.conf"
	fi
fi

if [ "${1:-}" = "--rollback" ]; then
	install -m 0644 "$backup/ss7e-kernel-log.py" "$target"
	if [ -f "$backup/60-idle.conf" ]; then
		install -D -m 0644 "$backup/60-idle.conf" "$override"
	else
		rm -f "$override"
	fi
	rm -f /run/ss7e-kernel-trace-ready
else
	install -m 0644 "$here/ss7e-kernel-log.py" "$target"
	install -D -m 0644 "$here/60-idle.conf" "$override"
fi

systemctl daemon-reload
systemctl restart ss7e-kernel-log.service
systemctl restart ss7e-kernel-log.timer
