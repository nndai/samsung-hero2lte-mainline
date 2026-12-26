#!/bin/sh
set -eu

[ "$#" -eq 1 ] && [ "$1" = 'ss7e-terminal:open' ] || exit 2

for target in ss7e ss7e-usb; do
    [ "$(ssh -o BatchMode=yes -o ConnectTimeout=3 "$target" id -un 2>/dev/null)" = ss7e ] || continue
    exec ssh -o BatchMode=yes "$target"
done

printf '%s\n' 'Could not connect to the S7 Edge over Wi-Fi or USB.' 'Press Enter to close.'
read -r unused || true
exit 1
