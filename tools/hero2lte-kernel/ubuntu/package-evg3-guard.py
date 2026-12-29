"""Build the protected hero2lte recovery and EVG3 / Ubuntu #45 switch pair."""
import argparse
import hashlib
from io import BytesIO
import lzma
from pathlib import Path
import struct
import subprocess
from zipfile import ZipFile

ANDROID = "Android-EVG3-NoRung-LDO34.zip"
UBUNTU = "Ubuntu-7.3-45-UFS.zip"
UPDATER = "META-INF/com/google/android/update-binary"
RECOVERY = "TWRP-hero2lte-system-ro.img"
# Full partition digests from this handset, before and after Samsung NEE CSC setup.
SYSTEM = (
    "172c551d60a08b76461938e4313dbdddfaa316554f9966ac22d68d5836cbbff4",
    "773d78faa48a5fce9931b922a5c56d0c287b94ef1adb9f870d703322e86dba19",
)
TWRP = "9bd374b55a7697794ba882e4585aa5b80481ca93e23f4a6449938afe5d6d4351"
GUARD = Path(__file__).with_name("twrp-system-guard.sh")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def align(n, size):
    return (n + size - 1) // size * size


def entries(data):
    offset = 0
    while True:
        header = data[offset:offset + 110]
        require(header[:6] == b"070701", "Expected newc ramdisk")
        size = int(header[54:62], 16)
        length = int(header[94:102], 16)
        name = data[offset + 110:offset + 109 + length]
        start = align(offset + 110 + length, 4)
        yield header, name, data[start:start + size]
        offset = align(start + size, 4)
        if name == b"TRAILER!!!":
            require(not any(data[offset:]), "Extra ramdisk data")
            return


def patch_ramdisk(data, guard):
    out = bytearray()

    def emit(header, name, content):
        h = bytearray(header)
        h[54:62] = b"%08x" % len(content)
        h[94:102] = b"%08x" % (len(name) + 1)
        out.extend(h + name + b"\0")
        out.extend(bytes(-len(out) % 4))
        out.extend(content)
        out.extend(bytes(-len(out) % 4))

    count = 0
    for header, name, content in entries(data):
        if name == b"init.recovery.service.rc":
            key = b"service recovery /sbin/recovery\n"
            require(content.count(key) == 1, "Unexpected recovery service")
            content = content.replace(key, b"service recovery /sbin/sh /system-guard.sh\n")
            h = bytearray(header)
            h[6:14] = b"7ffffffe"
            emit(h, b"system-guard.sh", guard)
            count += 1
        emit(header, name, content)
    require(count == 1, "Expected one recovery service")
    return bytes(out).ljust(align(len(out), 512), b"\0")


def recovery(blob):
    require(sha(blob) == TWRP, "Unexpected TWRP image")
    k, _, r, _, _, _, _, page, d = struct.unpack_from("<9I", blob, 8)
    start = page + align(k, page)
    dt = start + align(r, page)
    raw = lzma.decompress(blob[start:start + r], format=lzma.FORMAT_ALONE)
    guard = GUARD.read_bytes()
    subprocess.run(["sh", "-n"], input=guard, check=True)
    packed = lzma.compress(patch_ramdisk(raw, guard), format=lzma.FORMAT_ALONE)
    header = bytearray(blob[:page])
    struct.pack_into("<I", header, 16, len(packed))
    digest = hashlib.sha1()
    for part in (blob[page:page+k], packed, b"", blob[dt:dt+d]):
        digest.update(part)
        digest.update(struct.pack("<I", len(part)))
    header[576:596] = digest.digest()
    result = bytes(header) + blob[page:start] + packed.ljust(align(len(packed), page), b"\0") + blob[dt:]
    require(len(result) <= 48234496, "Recovery too large")
    return result


def check_system():
    return """say "Checking full Android SYSTEM. Please wait."
system_hash=$(sha256sum "$system") || abort "Cannot read SYSTEM."
case "${system_hash%% *}" in
    @DIGESTS@) ;;
    *) abort "Unknown SYSTEM. Keep TWRP open for verification. BOOT unchanged." ;;
esac

""".replace("@DIGESTS@", "|".join(SYSTEM))


def build(image, pair, out):
    twrp = recovery(image.read_bytes())
    ubuntu = (pair / UBUNTU).read_bytes()
    android = (pair / ANDROID).read_bytes()
    require(sha(ubuntu) == "8c93df3482ae0d53bccea9f16c4b57072af63260de15f8ff6618625f90e147b4", "Wrong Ubuntu ZIP")
    require(sha(android) == "24bb412664be6195800c503154d41d73adbfafdb9fe680ccfb0fd3b9991c2829", "Wrong Android ZIP")
    out.mkdir(parents=True, exist_ok=True)
    dest = out / "ss7e-dualboot"
    dest.mkdir(exist_ok=True)
    (out / RECOVERY).write_bytes(twrp)
    (dest / UBUNTU).write_bytes(ubuntu)
    with ZipFile(BytesIO(android)) as src, ZipFile(dest / ANDROID, "w") as target:
        for info in src.infolist():
            data = src.read(info)
            if info.filename == UPDATER:
                begin = data.index(b"system_prefix=")
                end = data.index(b'say "Writing Android-', begin)
                data = data[:begin] + check_system().encode() + data[end:]
                subprocess.run(["sh", "-n"], input=data, check=True)
            target.writestr(info, data)
    (dest / "SHA256SUMS").write_text("".join(
        f"{sha((dest / name).read_bytes())}  {name}\n" for name in (ANDROID, UBUNTU)))
    print("Padded RECOVERY", sha(twrp.ljust(48234496, b"\0")))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("image", "pair", "out"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    build(args.image, args.pair, args.out)
