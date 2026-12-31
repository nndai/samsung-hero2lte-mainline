from pathlib import Path
import gzip
import sys


def records(raw):
    offset = 0
    while raw[offset:offset+6] == b"070701":
        header = raw[offset:offset+110]
        size = int(header[54:62], 16)
        name_size = int(header[94:102], 16)
        name = raw[offset+110:offset+109+name_size].decode()
        pos = (offset+110+name_size+3) & ~3
        end = (pos+size+3) & ~3
        yield name, offset, pos, end, raw[pos:pos+size]
        offset = end


def enable_ufs_replay(archive):
    """Let ext4 replay its journal before orphan cleanup on the Ubuntu probe."""
    raw = gzip.decompress(archive)
    [(offset, pos, end, script)] = [
        (offset, pos, end, data) for name, offset, pos, end, data in records(raw)
        if name == "debian-init"
    ]
    # Only change the identified dual-boot UFS root. Keep removable media
    # probes at ro,noload and preserve all partition and root marker checks.
    old = b"mount -t ext4 -o ro,noload /dev/sda19 /ufs-root"
    new = b"mount -t ext4 -o ro /dev/sda19 /ufs-root"
    if script.count(old) != 1 or b"PART_ENTRY_NAME=UBUNTU" not in script:
        raise ValueError("Unexpected UFS boot script")
    script = script.replace(old, new)
    header = raw[:offset+54] + f"{len(script):08x}".encode() + raw[offset+62:pos]
    return gzip.compress(header + script + bytes(-len(script) % 4) + raw[end:], mtime=0)


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--enable-ufs-replay":
        updated = enable_ufs_replay(Path(sys.argv[2]).read_bytes())
        with Path(sys.argv[3]).open("xb") as output:
            output.write(updated)
        sys.exit(0)
    archive = Path(sys.argv[1])
    raw = gzip.decompress(archive.read_bytes())
    for name, _, _, _, data in records(raw):
        if name.lstrip("./") in sys.argv[2:]:
            if name.lstrip("./") == "bin/busybox":
                Path("trial-busybox").write_bytes(data)
            else:
                sys.stdout.buffer.write(data)
