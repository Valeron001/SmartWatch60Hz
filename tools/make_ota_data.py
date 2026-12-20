#!/usr/bin/env python3
"""Generate otadata image selecting ota_0 as a new (pending verify) image."""
import struct
import sys
import zlib


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <output.bin>", file=sys.stderr)
        return 2
    seq = 1
    state_new = 0
    seq_bytes = struct.pack("<I", seq)
    crc = zlib.crc32(seq_bytes, 0xFFFFFFFF) & 0xFFFFFFFF
    entry = struct.pack("<I20sII", seq, b"\x00" * 20, state_new, crc)
    data = bytearray(b"\xFF" * 8192)
    data[: len(entry)] = entry
    with open(sys.argv[1], "wb") as f:
        f.write(data)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
