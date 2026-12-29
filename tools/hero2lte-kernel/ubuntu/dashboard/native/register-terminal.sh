#!/bin/sh
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
settings="$HOME/.ss7e"
applications="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
entry=ss7e-open-terminal.desktop

install -d "$applications"
install -d -m 700 "$settings"
install -m 700 "$here/open-terminal.sh" "$settings/open-terminal.sh"
python3 - "$applications/$entry" "$settings/open-terminal.sh" <<'PY'
from pathlib import Path
from sys import argv

desktop, launcher = argv[1:]
# Escape the Exec argument, then escape backslashes for the desktop-entry value.
quoted = '"' + ''.join('\\' + c if c in ('\\', '`', '"', '$') else c for c in launcher) + '"'
quoted = quoted.replace('\\', '\\\\').replace('%', '%%')
Path(desktop).write_text(
    '[Desktop Entry]\n'
    'Type=Application\n'
    'Name=S7 Edge SSH\n'
    f'Exec={quoted} %u\n'
    'Terminal=true\n'
    'Categories=System;TerminalEmulator;\n'
    'MimeType=x-scheme-handler/ss7e-terminal;x-scheme-handler/ss7e-terminal-usb;\n',
    encoding='utf-8',
)
PY
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$applications"
fi
for scheme in ss7e-terminal ss7e-terminal-usb; do
    xdg-mime default "$entry" "x-scheme-handler/$scheme"
    test "$(xdg-mime query default "x-scheme-handler/$scheme")" = "$entry"
done
