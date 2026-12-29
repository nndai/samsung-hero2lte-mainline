#!/bin/sh
set -eu

[ "$#" -eq 1 ] || exit 2

connect() {
    [ "$(ssh -o BatchMode=yes -o StrictHostKeyChecking=yes -o ConnectTimeout=3 "$@" id -un)" = ss7e ] || return 1
    exec ssh -o BatchMode=yes -o StrictHostKeyChecking=yes "$@"
}

case "$1" in
    ss7e-terminal-usb:open)
        connect ss7e-usb || :
        printf '%s\n' 'USB SSH failed. Check the data cable and USB network.' 'Press Enter to close.'
        read -r unused || true
        exit 1 ;;
    ss7e-terminal:open) ;;
    *) exit 2 ;;
esac

# Keep the existing device key pin even on PCs configured with an old DHCP address.
name=ss7e-ubuntu.local
config=$(ssh -G ss7e)
host=$(printf '%s\n' "$config" | awk '$1 == "hostname" {print $2; exit}')
pin=$(printf '%s\n' "$config" | awk '$1 == "hostkeyalias" {print $2; exit}')
connect -4 -o "HostName=$name" -o "HostKeyAlias=${pin:-$host}" ss7e || :
if [ "$host" != "$name" ]; then
    connect ss7e || :
fi
connect ss7e-usb || :

printf '%s\n' 'Could not connect to the S7 Edge over Wi-Fi or USB.' 'Press Enter to close.'
read -r unused || true
exit 1
