from pathlib import Path
import hashlib
import gzip
from ramdisk import records
import subprocess
import sys

here = Path(__file__).resolve().parent
project = here.parent.parent
support = project / "src/samsung-hero2lte-mainline/tools/hero2lte-ram/support"
sys.path.insert(0, str(support))
from package import installer

baseline = here / "expected-full-sd.img"
debian = here.parent / "thermal70-phy-73/expected-full.img"
before = baseline.read_bytes()
assert hashlib.sha256(before).hexdigest() == "7440b5a4f16ff65f7e6624027cfbf1265ead4a619e95ec36bbfd96a68f84fcf9"
known = debian.parent
repo = project / "src/samsung-hero2lte-mainline"
if hashlib.sha256(debian.read_bytes()).hexdigest() != "48c703b9db063e183c5a746b3a42951e55febb84d47dea71ae815c219e94f096":
    raise ValueError("Unexpected Debian rollback")
raw = gzip.decompress((known / "initramfs.cpio.gz").read_bytes())
[(name, offset, pos, end, data)] = [record for record in records(raw)
                                 if record[0].lstrip("./") == "debian-init"]

data = (here / "ubuntu-init").read_bytes()
header = raw[offset:offset+54] + f"{len(data):08x}".encode() + raw[offset+62:pos]
out = here / "initramfs-trial.cpio.gz"
out.write_bytes(gzip.compress(raw[:offset] + header + data + bytes(-len(data)%4) + raw[end:], mtime=0))
image = here / "boot-ubuntu.img"
subprocess.run([sys.executable, str(repo / "tools/hero2lte-kernel/boot-assets.py"),
                "image", str(known / "bundle"), str(out), str(image),
                "--bootloader", "G935FXXU8ETI2"], check=True)
payload = image.read_bytes()

expected = here / "expected-full-ufs.img"
expected.write_bytes(payload + before[len(payload):])
for name, base, target in (
    ("ubuntu-ufs-BOOT-only", baseline, payload),
    ("rollback-ufs-to-debian-BOOT-only", expected, debian.read_bytes()),
):
    installer(here, name, base.read_bytes(), target, bootloader="G935FXXU8ETI2")
    subprocess.run([sys.executable, str(support / "test-installer.py"),
                    str(project / "assets/rom/TWRP_hero2lte-origin-for-kernel4.4.img"),
                    str(base), str(here / (name + ".zip")), "--bootloader", "G935FXXU8ETI2"], check=True)
print("Expected Ubuntu UFS BOOT", hashlib.sha256(expected.read_bytes()).hexdigest())
