#!/usr/bin/env python3
import argparse
import os
import shutil
import struct

MAGIC = 0x41484255


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--app", default="build/smartwatch_60hz.bin")
    parser.add_argument("--asset", default="build/anim/blackhole.bin")
    parser.add_argument("--offset", default="0x340000")
    parser.add_argument("--slot-size", default="0x7F0000")
    args = parser.parse_args()

    offset = int(args.offset, 0)
    slot_size = int(args.slot_size, 0)
    pristine = args.app + ".app"

    if not os.path.isfile(args.app):
        raise SystemExit(f"missing app binary: {args.app}")
    if not os.path.isfile(args.asset):
        raise SystemExit(f"missing asset: {args.asset}")

    with open(args.asset, "rb") as f:
        asset = f.read()
    if len(asset) < 4096 or struct.unpack_from("<I", asset, 0)[0] != MAGIC:
        raise SystemExit("asset header is invalid")

    app_size = os.path.getsize(args.app)
    if app_size <= offset:
        shutil.copyfile(args.app, pristine)
        print(f"pristine app: {app_size} bytes -> {pristine}")
    elif os.path.isfile(pristine):
        print(f"using saved pristine app: {pristine}")
    else:
        raise SystemExit(
            "app bin already padded and no pristine copy; run idf.py build"
        )

    app_size = os.path.getsize(pristine)
    if app_size > offset:
        raise SystemExit(
            f"app image {app_size} exceeds asset offset {offset}; reduce app or offset"
        )

    total = offset + len(asset)
    if total > slot_size:
        raise SystemExit(
            f"padded image {total} exceeds app slot {slot_size}; reduce frames"
        )

    with open(pristine, "rb") as f:
        image = bytearray(f.read())
    image += b"\x00" * (offset - len(image))
    image += asset
    with open(args.app, "wb") as f:
        f.write(image)

    print(
        f"padded {app_size} + pad {offset - app_size} + asset {len(asset)} "
        f"= {total} bytes"
    )
    print(f"offset=0x{offset:06X} slot=0x{slot_size:06X} free={slot_size - total}")
    print(f"out={args.app}")


if __name__ == "__main__":
    main()
