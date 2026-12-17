from pathlib import Path
import gzip
import hashlib
import subprocess
import sys

from ramdisk import records

here = Path(__file__).resolve().parent
project = here.parent.parent
repo = project / "src/samsung-hero2lte-mainline"
known = here.parent / "thermal70-phy-73"
sys.path.insert(0, str(repo / "tools/hero2lte-ram/support"))
from package import installer

source = known / "expected-full.img"
baseline = source.read_bytes()
assert hashlib.sha256(baseline).hexdigest() == "48c703b9db063e183c5a746b3a42951e55febb84d47dea71ae815c219e94f096"
raw = gzip.decompress((known / "initramfs.cpio.gz").read_bytes())
[(name, offset, pos, end, data)] = [record for record in records(raw)
                                 if record[0].lstrip("./") == "debian-init"]

check = b"""check_ubuntu() {
    [ -d "$1" ] && [ ! -L "$1" ] &&
        [ "$(cat "$1/etc/ss7e-root-id" 2>/dev/null)" = ss7e-ubuntu2404-v1 ] &&
        grep -Fxq 'ID=ubuntu' "$1/usr/lib/os-release" &&
        grep -Fxq 'VERSION_CODENAME=noble' "$1/usr/lib/os-release" &&
        [ -x "$1/usr/lib/systemd/systemd" ] &&
        [ "$(od -An -tx1 -j18 -N2 "$1/usr/lib/systemd/systemd" | tr -d ' \\n')" = b700 ]
}

"""
assert data.count(b"ufs_system() {") == 1
data = data.replace(b"ufs_system() {", check + b"ufs_system() {")
old = b'if [ -f /prefer-ufs ]; then'
assert data.count(old) == 1
data = data.replace(old, b"""try_ubuntu_sd() {
    mkdir /ubuntu-sd /ubuntu-ram || return 1
    for attempt in 1 2 3 4 5 6 7 8; do
        ready && break
        sleep 1
    done
    ready || return 1
    mount -t ext4 -o ro,noload "$root" /ubuntu-sd || return 1
    dir=/ubuntu-sd/ss7e-ubuntu2404
    if ! check_ubuntu "$dir" || ! mount -t tmpfs -o mode=0755,size=384m tmpfs /ubuntu-ram; then
        umount /ubuntu-sd
        return 1
    fi
    mkdir /ubuntu-ram/upper /ubuntu-ram/work
    if ! mount -t overlay -o "lowerdir=$dir,upperdir=/ubuntu-ram/upper,workdir=/ubuntu-ram/work" overlay /newroot; then
        umount /ubuntu-ram
        umount /ubuntu-sd
        return 1
    fi
    install_console_shutdown || log 'Ubuntu console shutdown setup failed'
    log 'switch_root to Ubuntu 24.04 LTS from microSD with RAM overlay'
    printf '\\033[2J\\033[HUBUNTU 24.04 LTS - GALAXY S7 EDGE\\n' > /dev/tty1
    switch_to_debian
}

try_ubuntu_sd
log 'Ubuntu root unavailable, trying Debian'
""" + old)
header = raw[offset:offset+54] + f"{len(data):08x}".encode() + raw[offset+62:pos]
out = here / "initramfs-sd-trial.cpio.gz"
out.write_bytes(gzip.compress(raw[:offset] + header + data + bytes(-len(data)%4) + raw[end:], mtime=0))
image = here / "boot-ubuntu-sd.img"
subprocess.run([sys.executable, str(repo / "tools/hero2lte-kernel/boot-assets.py"),
                "image", str(known / "bundle"), str(out), str(image),
                "--bootloader", "G935FXXU8ETI2"], check=True)
payload = image.read_bytes()
installed = payload + baseline[len(payload):]
(here / "expected-full-sd.img").write_bytes(installed)
for name, before, after in (("ubuntu-sd-BOOT-only", baseline, payload),
                            ("rollback-sd-BOOT-only", installed, baseline)):
    installer(here, name, before, after, bootloader="G935FXXU8ETI2")
    subprocess.run([sys.executable, str(repo / "tools/hero2lte-ram/support/test-installer.py"),
                    str(project / "assets/rom/TWRP_hero2lte-origin-for-kernel4.4.img"),
                    str(source if before is baseline else here / "expected-full-sd.img"),
                    str(here / (name + ".zip")), "--bootloader", "G935FXXU8ETI2"], check=True)
print("Expected BOOT", hashlib.sha256(installed).hexdigest())
