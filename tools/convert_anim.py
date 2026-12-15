#!/usr/bin/env python3
import argparse
import os
import struct
import zlib

import numpy as np
from PIL import Image

MAGIC = 0x41484255
VERSION = 1
FORMAT_RGB565 = 0
FORMAT_INDEXED8 = 2
HEADER_SIZE = 4096


def rgb565_bytes(palette_rgb):
    out = bytearray()
    for i in range(256):
        r, g, b = palette_rgb[i * 3 : i * 3 + 3]
        v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        out += bytes((v & 0xFF, (v >> 8) & 0xFF))
    return bytes(out)


def load_frames(path):
    names = sorted(n for n in os.listdir(path) if n.lower().endswith(".png"))
    if not names:
        raise SystemExit("no png frames")
    frames = [Image.open(os.path.join(path, n)).convert("RGB") for n in names]
    size = frames[0].size
    for f in frames:
        if f.size != size:
            raise SystemExit("frame size mismatch")
    return frames


def build_palette(frames):
    samples = []
    max_pixels = 400000
    per = max(1, max_pixels // max(1, len(frames)))
    for frame in frames:
        arr = np.asarray(frame, dtype=np.uint8)
        h, w = arr.shape[:2]
        step = max(1, int(round((h * w / float(per)) ** 0.5)))
        samples.append(arr[::step, ::step].reshape(-1, 3))
    pixels = np.concatenate(samples, axis=0)
    n = pixels.shape[0]
    wq = 512
    hq = (n + wq - 1) // wq
    padded = np.zeros((hq * wq, 3), dtype=np.uint8)
    padded[:n] = pixels
    ref = Image.fromarray(padded.reshape(hq, wq, 3), "RGB")
    q = ref.quantize(colors=256, method=Image.Quantize.MEDIANCUT)
    pal = q.getpalette()
    if pal is None:
        raise SystemExit("no palette")
    pal = (pal + [0] * (768 - len(pal)))[:768]
    rgb = np.array(pal, dtype=np.uint16).reshape(256, 3)
    sums = rgb.sum(axis=1)
    black_idx = int(np.argmin(sums))
    rgb[black_idx] = (0, 0, 0)
    pal_list = rgb.reshape(-1).tolist()
    pal_img = Image.new("P", (1, 1))
    pal_img.putpalette(pal_list)
    return pal_img, pal_list, black_idx


def frame_indexed(frame, pal_img, black_idx, dither):
    q = frame.quantize(palette=pal_img, dither=dither)
    idx = np.asarray(q, dtype=np.uint8).copy()
    src = np.asarray(frame, dtype=np.uint8)
    black = src.max(axis=2) <= 2
    idx[black] = black_idx
    return idx


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--in", dest="indir", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--format", choices=["rgb565", "indexed8"], default="indexed8")
    parser.add_argument("--preview", default="build/anim/preview_quant.gif")
    parser.add_argument("--loop-ms", type=int, default=0)
    parser.add_argument("--mode", choices=["sequence", "crossfade", "pingpong"],
                        default="sequence")
    parser.add_argument("--no-dither", action="store_true")
    args = parser.parse_args()

    frames = load_frames(args.indir)
    w, h = frames[0].size
    count = len(frames)
    fps = 30
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)

    dither = Image.Dither.NONE if args.no_dither else Image.Dither.FLOYDSTEINBERG
    if args.format == "rgb565":
        pal_img = None
        pal_bytes = b""
        black_idx = 0
        frame_bytes = w * h * 2
        format_id = FORMAT_RGB565
    else:
        pal_img, pal_list, black_idx = build_palette(frames)
        pal_rgb = np.array(pal_list, dtype=np.uint16).reshape(256, 3)
        pal_bytes = rgb565_bytes(pal_rgb.reshape(-1).tolist())
        frame_bytes = w * h + len(pal_bytes)
        frame_bytes = (frame_bytes + 3) & ~3
        format_id = FORMAT_INDEXED8

    payload = bytearray()
    preview = []
    for frame in frames:
        if args.format == "rgb565":
            arr = np.asarray(frame, dtype=np.uint16)
            r = (arr[..., 0] >> 3) & 0x1F
            g = (arr[..., 1] >> 2) & 0x3F
            b = (arr[..., 2] >> 3) & 0x1F
            v = ((r << 11) | (g << 5) | b).astype("<u2")
            data = v.tobytes()
            payload += data
            preview.append(frame)
        else:
            idx = frame_indexed(frame, pal_img, black_idx, dither)
            data = idx.tobytes() + pal_bytes
            if len(data) < frame_bytes:
                data += b"\x00" * (frame_bytes - len(data))
            payload += data
            pal_words = np.frombuffer(pal_bytes, dtype="<u2").astype(np.uint16)
            lut = np.empty((256, 3), dtype=np.uint8)
            lut[:, 0] = (((pal_words >> 11) & 0x1F) << 3)
            lut[:, 1] = (((pal_words >> 5) & 0x3F) << 2)
            lut[:, 2] = ((pal_words & 0x1F) << 3)
            preview.append(Image.fromarray(lut[idx], "RGB"))

    header = bytearray(HEADER_SIZE)
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    struct.pack_into(
        "<IHHHHHHII",
        header,
        0,
        MAGIC,
        VERSION,
        format_id,
        w,
        h,
        count,
        fps,
        frame_bytes,
        crc,
    )
    if args.loop_ms > 0:
        struct.pack_into("<I", header, 24, args.loop_ms)
    mode_value = {"sequence": 0, "crossfade": 1, "pingpong": 2}[args.mode]
    struct.pack_into("<I", header, 28, mode_value)
    with open(args.out, "wb") as f:
        f.write(header)
        f.write(payload)

    os.makedirs(os.path.dirname(args.preview) or ".", exist_ok=True)
    preview[0].save(
        args.preview,
        save_all=True,
        append_images=preview[1:],
        duration=int(1000 / fps),
        loop=0,
        optimize=True,
    )
    print(
        f"format={args.format} frames={count} size={w}x{h} frame_bytes={frame_bytes} "
        f"payload={len(payload)} total={HEADER_SIZE + len(payload)} crc=0x{crc:08X}"
    )
    print(f"out={args.out} preview={args.preview}")


if __name__ == "__main__":
    main()
