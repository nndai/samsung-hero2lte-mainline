"""Samsung BOOT codec from ss7e/kernel-rom44/pack.py."""
import hashlib
import struct
from typing import NamedTuple

BOOT_LIMIT = 41943040
DTBH_SHA = "ae676f2585a3d68c3a3ec77d8ebfec9c75fba1f76e2392ce7678869fb953ac53"
BOOTLOADER_DTBH = {
    "G935FXXU8EVG3": DTBH_SHA,
    "G935FXXU8ETI2": "cb747e2fb5bedd09fc3a1489c3ceabf2e57e6251a7d97413ddccd34d1b7a30a3",
}
TRAILER = b"SEANDROIDENFORCE"
ARM64_MAGIC = b"ARM\x64"


class Boot(NamedTuple):
    header: bytes
    kernel: bytes
    ramdisk: bytes
    dtb: bytes
    page: int


def aligned(length, page):
    return (length + page - 1) // page * page


def image_id(kernel, ramdisk, dtb):
    digest = hashlib.sha1()
    for section in (kernel, ramdisk, b"", dtb):
        digest.update(section)
        digest.update(struct.pack("<I", len(section)))
    return digest.digest().ljust(32, b"\0")


def arm64_image(kernel):
    if kernel[56:60] != ARM64_MAGIC:
        raise ValueError("expected an uncompressed arm64 Image")
    text_offset, image_size, flags = struct.unpack_from("<QQQ", kernel, 8)
    if image_size < len(kernel) or flags & 1:
        raise ValueError("invalid Image memory size or byte order")
    return text_offset, image_size, flags


def boot_prefix(full):
    kernel, _, ramdisk, _, second, _, _, page, dtbh, _ = struct.unpack_from("<10I", full, 8)
    if page != 2048 or second:
        raise ValueError("unexpected Samsung BOOT")
    end = page + sum((n + page - 1) // page * page for n in (kernel, ramdisk, dtbh))
    return full[:end + len(TRAILER)]


def parse_boot(blob):
    if blob[:8] != b"ANDROID!" or len(blob) < 2048 or len(blob) > BOOT_LIMIT:
        raise ValueError("invalid Samsung BOOT magic or length")
    kernel_size, _, ramdisk_size, _, second_size, _, _, page, dtb_size, _ = (
        struct.unpack_from("<10I", blob, 8)
    )
    if page != 2048 or second_size or not all((kernel_size, ramdisk_size, dtb_size)):
        raise ValueError("unexpected Samsung BOOT layout")
    pos = page
    sections = []
    for length in (kernel_size, ramdisk_size, dtb_size):
        end = pos + length
        next_page = aligned(end, page)
        if next_page > len(blob) or any(blob[end:next_page]):
            raise ValueError("invalid BOOT section boundary or padding")
        sections.append(blob[pos:end])
        pos = next_page
    if blob[pos:] != TRAILER or sections[2][:4] != b"DTBH":
        raise ValueError("DTBH or Samsung trailer mismatch")
    if blob[576:608] != image_id(*sections):
        raise ValueError("Samsung BOOT image ID mismatch")
    arm64_image(sections[0])
    return Boot(blob[:page], *sections, page)


def replace_kernel(base, kernel):
    original_offset, _, original_flags = arm64_image(base.kernel)
    offset, _, flags = arm64_image(kernel)
    if (offset, flags) != (original_offset, original_flags):
        raise ValueError("candidate arm64 text offset or flags differ from the ROM")
    header = bytearray(base.header)
    struct.pack_into("<I", header, 8, len(kernel))
    header[576:608] = image_id(kernel, base.ramdisk, base.dtb)
    body = b"".join(
        section.ljust(aligned(len(section), base.page), b"\0")
        for section in (kernel, base.ramdisk, base.dtb)
    )
    return bytes(header) + body + TRAILER
