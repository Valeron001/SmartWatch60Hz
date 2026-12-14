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


def parse_aspect(text):
    if not text:
        return None
    parts = text.replace("/", ":").split(":")
    if len(parts) != 2:
        raise SystemExit(f"bad crop aspect: {text}")
    aw, ah = float(parts[0]), float(parts[1])
    if aw <= 0 or ah <= 0:
        raise SystemExit(f"bad crop aspect: {text}")
    return aw / ah


def crop_aspect(frame, aspect):
    h, w = frame.shape[:2]
    cur = w / float(h)
    if abs(cur - aspect) < 1e-3:
        return frame
    if cur > aspect:
        nw = max(1, int(round(h * aspect)))
        x0 = (w - nw) // 2
        return frame[:, x0:x0 + nw]
    nh = max(1, int(round(w / aspect)))
    y0 = (h - nh) // 2
    return frame[y0:y0 + nh, :]


def composite_frame(frame, out_w, out_h, blur_sigma, dark):
    bg = fit_frame(frame, out_w, out_h, "cover").astype(np.float32)
    if blur_sigma > 0:
        bg = cv2.GaussianBlur(bg, (0, 0), blur_sigma)
    bg = np.clip(bg * dark, 0, 255).astype(np.uint8)
    h, w = frame.shape[:2]
    scale = min(out_w / w, out_h / h)
    nw = max(1, int(round(w * scale)))
    nh = max(1, int(round(h * scale)))
    resized = cv2.resize(frame, (nw, nh), interpolation=cv2.INTER_LANCZOS4)
    x0 = (out_w - nw) // 2
    y0 = (out_h - nh) // 2
    out = bg.copy()
    out[y0:y0 + nh, x0:x0 + nw] = resized
    return out


def to_image(bgr):
    return Image.fromarray(cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB), "RGB")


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
    parser.add_argument("--crop-aspect", default="")
    parser.add_argument("--direct", action="store_true")
    parser.add_argument("--composite", action="store_true")
    parser.add_argument("--blur-sigma", type=float, default=6.0)
    parser.add_argument("--bg-dark", type=float, default=0.6)
    parser.add_argument("--preview", default="build/anim/preview_keyframes.gif")
    args = parser.parse_args()
    crop = parse_aspect(args.crop_aspect)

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
          f"loop={loop_ms} ms; keyframes={args.keyframes}; "
          f"direct={args.direct}; composite={args.composite}; "
          f"crop={args.crop_aspect or 'none'}")

    os.makedirs(args.out, exist_ok=True)
    for name in os.listdir(args.out):
        if name.lower().endswith(".png"):
            os.remove(os.path.join(args.out, name))

    preview_images = []
    if args.direct:
        total = args.out_frames if args.out_frames > 0 else args.keyframes
        for i in range(total):
            t_ms = loop_ms * i / total
            cap.set(cv2.CAP_PROP_POS_MSEC, t_ms)
            ok, frame = cap.read()
            if not ok:
                raise SystemExit(f"cannot read frame at {t_ms:.0f} ms")
            if crop:
                frame = crop_aspect(frame, crop)
            if args.composite:
                frame = composite_frame(frame, args.width, args.height,
                                        args.blur_sigma, args.bg_dark)
            else:
                frame = fit_frame(frame, args.width, args.height, args.fit)
            img = to_image(frame)
            img.save(os.path.join(args.out, f"frame_{i:03d}.png"))
            preview_images.append(img)
        cap.release()
    else:
        keyframes = []
        for k in range(args.keyframes):
            t_ms = loop_ms * k / args.keyframes
            cap.set(cv2.CAP_PROP_POS_MSEC, t_ms)
            ok, frame = cap.read()
            if not ok:
                raise SystemExit(f"cannot read frame at {t_ms:.0f} ms")
            if crop:
                frame = crop_aspect(frame, crop)
            if args.composite:
                frame = composite_frame(frame, args.width, args.height,
                                        args.blur_sigma, args.bg_dark)
            else:
                frame = fit_frame(frame, args.width, args.height, args.fit)
            img = to_image(frame)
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
                img = Image.fromarray(mix, "RGB")
                img.save(os.path.join(args.out, f"frame_{i:03d}.png"))
                preview_images.append(img)
        else:
            preview_images = keyframes

    os.makedirs(os.path.dirname(args.preview) or ".", exist_ok=True)
    pw = max(1, args.width // 2)
    ph = max(1, args.height // 2)
    pv = [im.resize((pw, ph), Image.LANCZOS) for im in preview_images]
    pv[0].save(
        args.preview,
        save_all=True,
        append_images=pv[1:],
        duration=int(round(loop_ms / max(1, len(pv)))),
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
        f.write(f"crop_aspect={args.crop_aspect}\n")
        f.write(f"direct={args.direct}\n")
        f.write(f"composite={args.composite}\n")
    print(f"frames saved to {args.out}")
    print(f"preview={args.preview}")


if __name__ == "__main__":
    main()
