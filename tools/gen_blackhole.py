#!/usr/bin/env python3
import argparse
import math
import os

import numpy as np
from PIL import Image
from scipy.ndimage import binary_erosion, gaussian_filter


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def edge_vignette(w, h, fade_x, fade_y):
    u = np.linspace(0.0, 1.0, w, dtype=np.float32)[None, :]
    v = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None]
    mx = smoothstep(0.0, fade_x, u) * smoothstep(0.0, fade_x, 1.0 - u)
    my = smoothstep(0.0, fade_y, v) * smoothstep(0.0, fade_y, 1.0 - v)
    return (mx * my)[..., None]


def render_frame(static_img, lines, boost, out_w, out_h, cx, cy, phase,
                 dash_count, dash_duty, radial_phase):
    ch, cw, _ = static_img.shape
    ys, xs = np.mgrid[0:ch, 0:cw].astype(np.float32)
    dx = xs - cx
    dy = ys - cy
    r = np.sqrt(dx * dx + dy * dy) + 1e-4
    theta = np.arctan2(dy, dx)
    u = ((theta - phase + radial_phase * r) * dash_count / (2.0 * math.pi)) % 1.0
    edge = 0.08
    dash = smoothstep(0.0, edge, u) * (1.0 - smoothstep(dash_duty, dash_duty + edge, u))
    frame = static_img + lines * boost * dash[..., None]
    frame = np.clip(frame, 0.0, 255.0)
    img = Image.fromarray(frame.astype(np.uint8), "RGB").resize(
        (out_w, out_h), Image.LANCZOS
    )
    arr = np.asarray(img).astype(np.float32)
    arr *= edge_vignette(out_w, out_h, 0.10, 0.075)
    arr[arr < 1.5] = 0.0
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGB")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ref", default="images/blackHole1.png")
    parser.add_argument("--out", default="build/anim/png")
    parser.add_argument("--frames", type=int, default=34)
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--width", type=int, default=410)
    parser.add_argument("--height", type=int, default=330)
    parser.add_argument("--crop-width", type=int, default=621)
    parser.add_argument("--center-x", type=float, default=484.0)
    parser.add_argument("--center-y", type=float, default=220.0)
    parser.add_argument("--base-sigma", type=float, default=7.0)
    parser.add_argument("--faint", type=float, default=0.12)
    parser.add_argument("--contour", type=int, default=6)
    parser.add_argument("--dash-count", type=int, default=32)
    parser.add_argument("--dash-duty", type=float, default=0.24)
    parser.add_argument("--turns", type=float, default=0.5)
    parser.add_argument("--radial-phase", type=float, default=0.004)
    parser.add_argument("--preview", default="build/anim/preview.gif")
    args = parser.parse_args()

    os.makedirs(args.out, exist_ok=True)
    src = Image.open(args.ref).convert("RGB")
    sw, sh = src.size
    cw = args.crop_width
    x0 = int(round(args.center_x - cw / 2))
    x0 = max(0, min(sw - cw, x0))
    crop = np.asarray(src.crop((x0, 0, x0 + cw, sh))).astype(np.float32)
    cx = args.center_x - x0
    cy = args.center_y

    base = gaussian_filter(crop, sigma=(args.base_sigma, args.base_sigma, 0.0))
    lines = np.maximum(crop - base, 0.0)
    object_mask = base.max(axis=2) > 5.0
    inner = binary_erosion(object_mask, iterations=max(0, args.contour))
    inner = inner.astype(np.float32)
    moving_lines = lines * inner[..., None]
    static_img = crop - moving_lines * (1.0 - args.faint)
    boost = 1.0 - args.faint
    print(f"line pixels={int((lines.max(axis=2) > 0).sum())} inner={int(inner.sum())}")

    cells = max(1, int(round(args.turns * args.dash_count)))
    turns = cells / float(args.dash_count)

    period = float(args.frames)
    preview_frames = []
    for i in range(args.frames):
        t = period * i / args.frames
        phase = 2.0 * math.pi * turns * t / period
        if i == 0:
            img = render_frame(static_img, moving_lines, boost, args.width, args.height,
                               cx, cy, 0.0, args.dash_count, args.dash_duty,
                               args.radial_phase)
        else:
            sub = []
            for k in range(2):
                tt = t + k * (period / args.frames) * 0.5
                ph = 2.0 * math.pi * turns * tt / period
                sub.append(np.asarray(render_frame(
                    static_img, moving_lines, boost, args.width, args.height,
                    cx, cy, ph, args.dash_count, args.dash_duty,
                    args.radial_phase)).astype(np.float32))
            img = Image.fromarray(np.clip(np.mean(sub, axis=0), 0, 255).astype(np.uint8), "RGB")
        img.save(os.path.join(args.out, f"frame_{i:03d}.png"))
        preview_frames.append(img)

    os.makedirs(os.path.dirname(args.preview), exist_ok=True)
    dur = int(1000 / args.fps)
    preview_frames[0].save(
        args.preview,
        save_all=True,
        append_images=preview_frames[1:],
        duration=dur,
        loop=0,
        optimize=True,
    )
    preview_frames[0].resize((205, 165), Image.LANCZOS).save(
        os.path.join(os.path.dirname(args.preview), "preview_first_small.png")
    )
    print(f"frames={args.frames} size={args.width}x{args.height} out={args.out}")
    print(f"dash_count={args.dash_count} cells={cells} turns={turns:.4f}")
    print(f"preview={args.preview}")


if __name__ == "__main__":
    main()
