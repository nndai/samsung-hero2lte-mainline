#!/usr/bin/env python3
"""Build reciprocal BOOT-only installers from a 4.19 RAM probe and its tested 4.4 baseline."""
import hashlib
import lzma
from pathlib import Path
import struct
import sys
from zipfile import ZipFile, ZipInfo

from boot_format import BOOT_LIMIT, parse_boot, replace_kernel

support = Path(__file__).resolve().parent
baseline_hash = "00d461ad46003b6b3719d872bac1c5f4b40cee363d8fbdd5296a5721ead0b21a"
meta = "META-INF/com/google/android"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def installer(output, name, base, target):
    script = (support / "update-binary.in").read_text()
    guards = """[ "$(getprop ro.boot.hw_rev)" = 9 ] || abort "Unexpected hardware revision."
[ "$(getprop ro.bootloader)" = G935FXXU8EVG3 ] || abort "Unexpected bootloader."
"""
    if script.count("\nbootdev=\n") != 1:
        raise ValueError("BOOT installer template changed")
    script = script.replace("\nbootdev=\n", "\n" + guards + "bootdev=\n")
    script = script.replace("the 2026-11-26 ROM template", "the expected start image")
    script = script.replace("the verified LineageOS 24 kernel", name)
    for tag, data in (("BASE", base), ("PAYLOAD", target)):
        script = script.replace(f"@{tag}_SIZE@", str(len(data)))
        script = script.replace(f"@{tag}_SHA@", sha(data))
    path = output / (name + ".zip")
    with ZipFile(path, "x") as archive:
        for filename, data, mode in (
            ("boot.img", target, 0o100644),
            (f"{meta}/update-binary", script.encode(), 0o100755),
            (f"{meta}/updater-script", b"# BOOT only\n", 0o100644),
        ):
            info = ZipInfo(filename)
            info.create_system = 3
            info.external_attr = mode << 16
            archive.writestr(info, data)
    with ZipFile(path) as archive:
        if archive.testzip() or archive.read("boot.img") != target:
            raise ValueError("ZIP validation failed")


def main():
    build, installed, output = map(Path, sys.argv[1:])
    config = set((build / ".config").read_text().splitlines())
    required = {"CONFIG_HERO2LTE_RAM_BOOT=y", "CONFIG_VMAP_STACK=y",
                "CONFIG_RELOCATABLE=y", "CONFIG_PSTORE_CONSOLE=y",
                "CONFIG_PSTORE_RAM=y", "# CONFIG_BLOCK is not set",
                "# CONFIG_USB_SUPPORT is not set", "# CONFIG_NET is not set"}
    if "CONFIG_HERO2LTE_USB_BOOT=y" in config:
        required.remove("# CONFIG_USB_SUPPORT is not set")
        required.update({"CONFIG_USB_DWC3_GADGET=y", "CONFIG_USB_G_SERIAL=y",
                         "CONFIG_USB_DWC3_EXYNOS=y", "CONFIG_USB_F_ACM=y",
                         "CONFIG_FW_LOADER=y", "# CONFIG_USB is not set"})
    if "CONFIG_HERO2LTE_SD_RO=y" in config:
        required.remove("# CONFIG_BLOCK is not set")
        required.update({"CONFIG_BLOCK=y", "CONFIG_MMC_BLOCK=y",
                         "CONFIG_MMC_DW_EXYNOS=y", "CONFIG_VFAT_FS=y", "CONFIG_EXT4_FS=y",
                         "# CONFIG_SCSI is not set",
                         "# CONFIG_SWAP is not set", "# CONFIG_BLK_DEV_LOOP is not set",
                         "# CONFIG_I2C_CHARDEV is not set"})
        if "CONFIG_HERO2LTE_WIFI=y" in config:
            required.remove("# CONFIG_NET is not set")
            required.update({"CONFIG_NR_CPUS=4", "CONFIG_PCI=y", "CONFIG_PCIE_DW_HOST=y",
                             "CONFIG_BRCMFMAC_PCIE=y", "CONFIG_NET=y"})
        else:
            required.add("# CONFIG_PCI is not set")
        for opt in ("SCSI_UFSHCD", "ATA", "BLK_DEV_NVME", "MMC_SDHCI", "BLK_DEV_DM", "BLK_DEV_RAM",
                    "USB_STORAGE", "DEVMEM", "MMC_TEST", "MMC_DEBUG"):
            if any(f"CONFIG_{opt}={kind}" in config for kind in ("y","m")):
                raise ValueError(f"Unexpected raw storage option: {opt}")
    if required - config:
        raise ValueError(f"Wrong RAM profile, missing {sorted(required - config)}")
    baseline = installed.read_bytes()
    if sha(baseline) != baseline_hash:
        raise ValueError("Unexpected rollback image")
    old = parse_boot(baseline)
    if replace_kernel(old, old.kernel) != baseline:
        raise ValueError("BOOT template round-trip failed")
    kernel = (build / "arch/arm64/boot/Image").read_bytes()
    ramdisk = (build / "initramfs.cpio.xz").read_bytes()
    if len(ramdisk) > 16 * 1024 * 1024:
        raise ValueError("S-Boot initrd range exceeds FDT selector limit")
    decoder = lzma.LZMADecompressor()
    if not decoder.decompress(ramdisk).startswith(b"070701") or not decoder.eof or decoder.unused_data or decoder.check != lzma.CHECK_CRC32:
        raise ValueError("Expected one XZ/CRC32 newc ramdisk")
    header = bytearray(old.header)
    struct.pack_into("<I", header, 16, len(ramdisk))
    probe = replace_kernel(old._replace(header=bytes(header), ramdisk=ramdisk), kernel)
    new = parse_boot(probe)
    if (new.dtb, new.kernel, new.ramdisk) != (old.dtb, kernel, ramdisk):
        raise ValueError("BOOT sections differ")
    if len(probe) >= len(baseline) or len(baseline) > BOOT_LIMIT:
        raise ValueError("Rollback must cover all bytes written")
    for start, end in ((0, 8), (12, 16), (20, 576), (608, old.page)):
        if old.header[start:end] != new.header[start:end]:
            raise ValueError("Unexpected BOOT header change")
    output.mkdir()
    (output / "boot-4.19-ram.img").write_bytes(probe)
    (output / "boot-4.4-rollback.img").write_bytes(baseline)
    installer(output, "hero2lte-4.19-ram", baseline, probe)
    installer(output, "hero2lte-4.4-rollback", probe, baseline)
    with (output / "SHA256SUMS").open("w") as manifest:
        for path in sorted(output.iterdir()):
            if path.suffix in (".img", ".zip"):
                data = path.read_bytes()
                print(path.name, len(data), sha(data))
                print(sha(data), path.name, sep="  ", file=manifest)


if __name__ == "__main__":
    main()
