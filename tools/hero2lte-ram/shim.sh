#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail
out=$(realpath "${1:?build output}")
here=$(dirname "$(realpath "$0")")
dtb=${2:-exynos8890-hero2lte-ram.dtb}
base=https://raw.githubusercontent.com/proshiv85-byte/dream2lte-mainline/01355fe5e10c2be963154aeddc28d20fef0e9e12/shim
mkdir -p "$out/shim-upstream" "$out/shim"
while read -r digest file; do
	path="$out/shim-upstream/$file"
	if [[ ! -f "$path" ]]; then
		curl -fsSL --retry 2 --max-time 30 "$base/$file" -o "$path"
	fi
	printf '%s  %s\n' "$digest" "$path" | sha256sum -c -
	install -m 0644 "$path" "$out/shim/$file"
done < "$here/shim.sha256"
python3 - "$out/shim/shim.S" <<'PY'
import sys
from pathlib import Path

path = Path(sys.argv[1])
source = path.read_text()
changes = {
    "#define PMU_INFORM2\t\t0x16480808": "#define PMU_INFORM2\t\t0x105c0808",
    "#define PMU_INFORM3\t\t0x1648080c": "#define PMU_INFORM3\t\t0x105c080c",
    "\tldr\tx4, =DECON_F_HW_SW_TRIG\n\tldr\tw5, =DECON_TRIG_VAL\n\tstr\tw5, [x4]\n": "",
}
for old, new in changes.items():
    if source.count(old) != 1:
        raise ValueError(f"unexpected upstream shim: {old!r}")
    source = source.replace(old, new)
path.write_text(source)
PY
make -C "$out/shim" IMAGE="$out/linux/arch/arm64/boot/Image" \
	DTB="$out/linux/arch/arm64/boot/dts/exynos/$dtb" \
	DEV_RECOVERY=1 LZ4=0
