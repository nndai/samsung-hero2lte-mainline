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


if __name__ == "__main__":
    archive = Path(sys.argv[1])
    raw = gzip.decompress(archive.read_bytes())
    for name, _, _, _, data in records(raw):
        if name.lstrip("./") in sys.argv[2:]:
            if name.lstrip("./") == "bin/busybox":
                Path("trial-busybox").write_bytes(data)
            else:
                sys.stdout.buffer.write(data)
