#!/usr/bin/env python3
import argparse
import math
import os

import cv2
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def edge_vignette(w, h, fade_x, fade_y):
    u = np.linspace(0.0, 1.0, w, dtype=np.float32)[None, :]
    v = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None]
    mx = smoothstep(0.0, fade_x, u) * smoothstep(0.0, fade_x, 1.0 - u)
    my = smoothstep(0.0, fade_y, v) * smoothstep(0.0, fade_y, 1.0 - v)
    return (mx * my)[..., None]


def _bezier(p0, p1, p2, n):
    out = []
    for i in range(n):
        t = i / float(n - 1)
        x = (1.0 - t) ** 2 * p0[0] + 2.0 * (1.0 - t) * t * p1[0] + t * t * p2[0]
        y = (1.0 - t) ** 2 * p0[1] + 2.0 * (1.0 - t) * t * p1[1] + t * t * p2[1]
        out.append((x, y))
    return out


def hat_path(cx, cy, rx, ry, brim_top, brim_bot, x_left, x_right, join):
    join_l = cx - rx - join
    join_r = cx + rx + join
    pts = []
    for x in np.linspace(x_left, join_l, 90):
        pts.append((x, brim_top))
    pts += _bezier((join_l, brim_top), (cx - rx, brim_top), (cx - rx, cy), 40)[1:]
    theta = np.linspace(math.pi, 2.0 * math.pi, 361)[1:]
    for a in theta:
        pts.append((cx + rx * math.cos(a), cy + ry * math.sin(a)))
    pts += _bezier((cx + rx, cy), (cx + rx, brim_top), (join_r, brim_top), 40)[1:]
    for x in np.linspace(join_r, x_right, 90)[1:]:
        pts.append((x, brim_top))
    pts.append((x_right, brim_bot))
    for x in np.linspace(x_right, x_left, 200)[1:]:
        pts.append((x, brim_bot))
    pts.append((x_left, brim_top))
    arr = np.array(pts, dtype=np.float64)
    d = np.sqrt(((np.diff(arr, axis=0)) ** 2).sum(axis=1))
    cum = np.concatenate([[0.0], np.cumsum(d)])
    length = float(cum[-1])
    s = np.arange(0.0, length, 1.0)
    xs = np.interp(s, cum, arr[:, 0])
    ys = np.interp(s, cum, arr[:, 1])
    return np.stack([xs, ys], axis=1), length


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
    parser.add_argument("--dome-rx", type=float, default=125.0)
    parser.add_argument("--dome-ry", type=float, default=118.0)
    parser.add_argument("--brim-top", type=float, default=4.0)
    parser.add_argument("--brim-bot", type=float, default=36.0)
    parser.add_argument("--branch-join", type=float, default=16.0)
    parser.add_argument("--x-left", type=float, default=15.0)
    parser.add_argument("--x-right", type=float, default=606.0)
    parser.add_argument("--wave-count", type=int, default=3)
    parser.add_argument("--line-width", type=int, default=2)
    parser.add_argument("--glow-width", type=int, default=5)
    parser.add_argument("--glow-blur", type=float, default=1.1)
    parser.add_argument("--seed", type=int, default=1)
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
    base = np.clip(base * 1.06, 0, 255)
    static_bgr = cv2.cvtColor(base.astype(np.uint8), cv2.COLOR_RGB2BGR)

    xy, length = hat_path(cx, cy, args.dome_rx, args.dome_ry,
                          cy + args.brim_top, cy + args.brim_bot,
                          args.x_left, args.x_right, args.branch_join)
    print(f"hat loop length={length:.0f}px")

    blue = np.array([255, 140, 40], dtype=np.float32)
    T = args.frames / float(args.fps)
    preview_frames = []
    for i in range(args.frames):
        t = T * i / args.frames
        frame = static_bgr.copy()
        glow = np.zeros_like(frame)
        for k in range(0, len(xy) - 1, 2):
            s = k
            wave = 0.52 + 0.48 * (0.5 + 0.5 * math.cos(
                2.0 * math.pi * (args.wave_count * s / length - t / T)))
            col = np.clip(blue * wave, 0, 255).astype(np.uint8)
            bgr = (int(col[0]), int(col[1]), int(col[2]))
            seg = xy[k:k + 3].reshape(-1, 1, 2).astype(np.int32)
            if len(seg) >= 2:
                cv2.polylines(frame, [seg], False, bgr, args.line_width, cv2.LINE_AA)
                gcol = (int(col[0] * 0.45), int(col[1] * 0.45), int(col[2] * 0.45))
                cv2.polylines(glow, [seg], False, gcol, args.glow_width, cv2.LINE_AA)
        glow = cv2.GaussianBlur(glow, (0, 0), args.glow_blur)
        frame = cv2.add(frame, glow)
        rgb = cv2.cvtColor(frame, cv2.COLOR_BGR2RGB)
        img = Image.fromarray(rgb, "RGB").resize((args.width, args.height), Image.LANCZOS)
        arr = np.asarray(img).astype(np.float32)
        arr *= edge_vignette(args.width, args.height, 0.10, 0.075)
        arr[arr < 1.5] = 0.0
        img = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGB")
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
