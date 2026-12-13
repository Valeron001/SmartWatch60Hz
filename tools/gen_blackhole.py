#!/usr/bin/env python3
import argparse
import math
import os

import numpy as np
from PIL import Image
from scipy.ndimage import map_coordinates


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def sample_bilinear(img, xs, ys):
    out = np.empty(xs.shape + (3,), dtype=np.float32)
    for c in range(3):
        out[..., c] = map_coordinates(
            img[..., c], [ys, xs], order=1, mode="nearest"
        )
    return out


def edge_vignette(w, h, fade_x, fade_y):
    u = np.linspace(0.0, 1.0, w, dtype=np.float32)[None, :]
    v = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None]
    mx = smoothstep(0.0, fade_x, u) * smoothstep(0.0, fade_x, 1.0 - u)
    my = smoothstep(0.0, fade_y, v) * smoothstep(0.0, fade_y, 1.0 - v)
    return (mx * my)[..., None]


def render_frame(crop, out_w, out_h, cx, cy, phase, swirl, radial_amp):
    ch, cw, _ = crop.shape
    ys, xs = np.mgrid[0:ch, 0:cw].astype(np.float32)
    dx = xs - cx
    dy = ys - cy
    r = np.sqrt(dx * dx + dy * dy) + 1e-4
    theta = np.arctan2(dy, dx)
    gain = smoothstep(70.0, 130.0, r)
    rn = np.clip(r / 300.0, 0.0, 2.0)
    dtheta = swirl * gain * (
        0.11 * np.power(rn, 0.85) * (np.sin(phase - 3.0 * theta + 0.7) - np.sin(-3.0 * theta + 0.7))
        + 0.055 * np.power(rn, 0.55) * (np.sin(2.0 * phase - 1.0 * theta + 2.1) - np.sin(-1.0 * theta + 2.1))
    )
    dr = radial_amp * gain * 0.018 * rn * (
        np.sin(phase + 1.3) - math.sin(1.3)
    )
    rs = np.maximum(r * (1.0 + dr), 0.0)
    ts = theta - dtheta
    xs_src = cx + rs * np.cos(ts)
    ys_src = cy + rs * np.sin(ts)
    warped = sample_bilinear(crop, xs_src, ys_src)
    frame = np.clip(warped, 0.0, 255.0)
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
    parser.add_argument("--swirl", type=float, default=1.0)
    parser.add_argument("--radial", type=float, default=1.0)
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

    period = float(args.frames)
    preview_frames = []
    for i in range(args.frames):
        t = period * i / args.frames
        phase = 2.0 * math.pi * t / period
        if i == 0:
            img = render_frame(crop, args.width, args.height, cx, cy, 0.0, args.swirl, args.radial)
        else:
            sub = []
            for k in range(2):
                tt = t + k * (period / args.frames) * 0.5
                ph = 2.0 * math.pi * tt / period
                sub.append(np.asarray(render_frame(crop, args.width, args.height, cx, cy, ph, args.swirl, args.radial)).astype(np.float32))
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
    print(f"preview={args.preview}")


if __name__ == "__main__":
    main()
