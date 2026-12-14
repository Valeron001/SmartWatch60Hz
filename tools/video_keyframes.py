#!/usr/bin/env python3
import argparse
import os

import cv2
import numpy as np
from PIL import Image


def fit_frame(frame, out_w, out_h, mode):
    h, w = frame.shape[:2]
    if mode == "contain":
        scale = min(out_w / w, out_h / h)
    else:
        scale = max(out_w / w, out_h / h)
    nw = max(1, int(round(w * scale)))
    nh = max(1, int(round(h * scale)))
    resized = cv2.resize(frame, (nw, nh), interpolation=cv2.INTER_LANCZOS4)
    canvas = np.zeros((out_h, out_w, 3), dtype=np.uint8)
    x0 = (out_w - nw) // 2
    y0 = (out_h - nh) // 2
    xs0 = max(0, -x0)
    ys0 = max(0, -y0)
    xs1 = min(nw, out_w - x0)
    ys1 = min(nh, out_h - y0)
    canvas[y0 + ys0:y0 + ys1, x0 + xs0:x0 + xs1] = \
        resized[ys0:ys1, xs0:xs1]
    return canvas


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--video", default="images/blackHoleVideo.mp4")
    parser.add_argument("--out", default="build/anim/png")
    parser.add_argument("--width", type=int, default=410)
    parser.add_argument("--height", type=int, default=330)
    parser.add_argument("--keyframes", type=int, default=16)
    parser.add_argument("--out-frames", type=int, default=0)
    parser.add_argument("--loop-ms", type=int, default=0)
    parser.add_argument("--fit", choices=["cover", "contain"], default="cover")
    parser.add_argument("--preview", default="build/anim/preview_keyframes.gif")
    args = parser.parse_args()

    cap = cv2.VideoCapture(args.video)
    if not cap.isOpened():
        raise SystemExit(f"cannot open {args.video}")
    fps = cap.get(cv2.CAP_PROP_FPS)
    count = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
    duration_ms = int(round(count / fps * 1000.0)) if fps > 0 else 0
    loop_ms = args.loop_ms if args.loop_ms > 0 else duration_ms
    if loop_ms <= 0:
        raise SystemExit("bad video duration")
    print(f"video: {count} frames, {fps:.3f} fps, {duration_ms} ms; "
          f"loop={loop_ms} ms; keyframes={args.keyframes}")

    os.makedirs(args.out, exist_ok=True)
    for name in os.listdir(args.out):
        if name.lower().endswith(".png"):
            os.remove(os.path.join(args.out, name))
    keyframes = []
    for k in range(args.keyframes):
        t_ms = loop_ms * k / args.keyframes
        cap.set(cv2.CAP_PROP_POS_MSEC, t_ms)
        ok, frame = cap.read()
        if not ok:
            raise SystemExit(f"cannot read frame at {t_ms:.0f} ms")
        frame = fit_frame(frame, args.width, args.height, args.fit)
        rgb = cv2.cvtColor(frame, cv2.COLOR_BGR2RGB)
        img = Image.fromarray(rgb, "RGB")
        if args.out_frames <= 0:
            img.save(os.path.join(args.out, f"key_{k:03d}.png"))
        keyframes.append(img)
    cap.release()

    if args.out_frames > 0:
        for i in range(args.out_frames):
            u = i / float(args.out_frames) * args.keyframes
            k0 = int(u) % args.keyframes
            k1 = (k0 + 1) % args.keyframes
            frac = u - int(u)
            a = np.asarray(keyframes[k0], dtype=np.float32)
            b = np.asarray(keyframes[k1], dtype=np.float32)
            mix = np.clip(a * (1.0 - frac) + b * frac, 0, 255).astype(np.uint8)
            Image.fromarray(mix, "RGB").save(
                os.path.join(args.out, f"frame_{i:03d}.png")
            )

    os.makedirs(os.path.dirname(args.preview) or ".", exist_ok=True)
    preview = []
    total = max(args.keyframes, int(round(loop_ms / 1000.0 * 15.0)))
    for i in range(total):
        u = i / float(total) * args.keyframes
        k0 = int(u) % args.keyframes
        k1 = (k0 + 1) % args.keyframes
        frac = u - int(u)
        a = np.asarray(keyframes[k0], dtype=np.float32)
        b = np.asarray(keyframes[k1], dtype=np.float32)
        mix = np.clip(a * (1.0 - frac) + b * frac, 0, 255).astype(np.uint8)
        img = Image.fromarray(mix, "RGB").resize(
            (args.width // 2, args.height // 2), Image.LANCZOS
        )
        preview.append(img)
    preview[0].save(
        args.preview,
        save_all=True,
        append_images=preview[1:],
        duration=66,
        loop=0,
        optimize=True,
    )
    with open(os.path.join(os.path.dirname(args.preview) or ".",
                           "keyframes_meta.txt"), "w", encoding="utf-8") as f:
        f.write(f"video={args.video}\n")
        f.write(f"loop_ms={loop_ms}\n")
        f.write(f"keyframes={args.keyframes}\n")
        f.write(f"size={args.width}x{args.height}\n")
        f.write(f"fit={args.fit}\n")
    print(f"keyframes saved to {args.out}")
    print(f"preview={args.preview}")


if __name__ == "__main__":
    main()
