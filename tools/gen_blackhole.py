#!/usr/bin/env python3
import argparse
import math
import os

import cv2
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


def make_loop(cx, cy, rx, ry_top, ry_bottom, wave_amp, phase1, phase2):
    theta = np.linspace(0.0, 2.0 * math.pi, 1440, endpoint=False)
    wav = 1.0 + wave_amp * np.sin(7.0 * theta + phase1) \
        + wave_amp * 0.65 * np.sin(11.0 * theta + phase2)
    sin_t = np.sin(theta)
    cos_t = np.cos(theta)
    ry = np.where(sin_t >= 0.0, ry_bottom, ry_top)
    x = cx + rx * wav * cos_t
    y = cy + ry * wav * sin_t
    pts = np.stack([x, y], axis=1)
    pts = np.vstack([pts, pts[0]])
    d = np.sqrt(((np.diff(pts, axis=0)) ** 2).sum(axis=1))
    cum = np.concatenate([[0.0], np.cumsum(d)])
    length = float(cum[-1])
    s = np.arange(0.0, length, 1.0)
    xs = np.interp(s, cum, pts[:, 0])
    ys = np.interp(s, cum, pts[:, 1])
    xy = np.stack([xs, ys], axis=1)
    return xy, length


def render_frame(static_bgr, lines, t, glow_blur):
    frame = static_bgr.copy()
    glow = np.zeros_like(frame)
    for ln in lines:
        xy = ln["xy"]
        length = ln["length"]
        period = ln["period"]
        seg_len = ln["seg_len"]
        phase = (ln["offset"] + ln["speed"] * t) % period
        s = phase
        while s < length:
            a = int(max(0.0, s))
            b = int(min(length, s + seg_len))
            if b - a >= 2:
                pts = xy[a:b].reshape(-1, 1, 2).astype(np.int32)
                cv2.polylines(frame, [pts], False, ln["color"], 1, cv2.LINE_AA)
                cv2.polylines(glow, [pts], False, ln["glow"], 3, cv2.LINE_AA)
            if s + seg_len > length:
                rem = int(s + seg_len - length)
                if rem >= 2:
                    pts = xy[0:min(rem, int(length))].reshape(-1, 1, 2).astype(np.int32)
                    if len(pts) >= 2:
                        cv2.polylines(frame, [pts], False, ln["color"], 1, cv2.LINE_AA)
                        cv2.polylines(glow, [pts], False, ln["glow"], 3, cv2.LINE_AA)
            s += period
    glow = cv2.GaussianBlur(glow, (0, 0), glow_blur)
    return cv2.add(frame, glow)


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
    parser.add_argument("--faint", type=float, default=0.08)
    parser.add_argument("--contour", type=int, default=6)
    parser.add_argument("--loops", type=int, default=64)
    parser.add_argument("--rx-min", type=float, default=112.0)
    parser.add_argument("--rx-max", type=float, default=300.0)
    parser.add_argument("--ry-top-min", type=float, default=105.0)
    parser.add_argument("--ry-top-max", type=float, default=170.0)
    parser.add_argument("--ry-bot-min", type=float, default=105.0)
    parser.add_argument("--ry-bot-max", type=float, default=195.0)
    parser.add_argument("--wave-amp", type=float, default=0.018)
    parser.add_argument("--seg-len", type=float, default=32.0)
    parser.add_argument("--gap-min", type=int, default=2)
    parser.add_argument("--gap-max", type=int, default=3)
    parser.add_argument("--vmin", type=float, default=56.0)
    parser.add_argument("--vmax", type=float, default=112.0)
    parser.add_argument("--glow-blur", type=float, default=0.9)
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
    lines_layer = np.maximum(crop - base, 0.0)
    object_mask = base.max(axis=2) > 5.0
    inner = binary_erosion(object_mask, iterations=max(0, args.contour))
    moving_lines = lines_layer * inner[..., None]
    static_img = crop - moving_lines * (1.0 - args.faint)
    static_bgr = cv2.cvtColor(np.clip(static_img, 0, 255).astype(np.uint8),
                              cv2.COLOR_RGB2BGR)

    rng = np.random.default_rng(args.seed)
    T = args.frames / float(args.fps)
    vmax = min(args.vmax, 2.0 * args.vmin)
    lines = []
    for i in range(args.loops):
        u = (i + 0.5) / args.loops
        rx = args.rx_min + (args.rx_max - args.rx_min) * u
        ry_top = args.ry_top_min + (args.ry_top_max - args.ry_top_min) * u
        ry_bot = args.ry_bot_min + (args.ry_bot_max - args.ry_bot_min) * u
        phase1 = float(rng.uniform(0.0, 2.0 * math.pi))
        phase2 = float(rng.uniform(0.0, 2.0 * math.pi))
        xy, length = make_loop(cx, cy, rx, ry_top, ry_bot,
                               args.wave_amp, phase1, phase2)
        xi = np.clip(xy[:, 0].astype(np.int32), 0, crop.shape[1] - 1)
        yi = np.clip(xy[:, 1].astype(np.int32), 0, crop.shape[0] - 1)
        color_rgb = crop[yi, xi].mean(axis=0)
        desired = args.vmin + (vmax - args.vmin) * u
        gap = int(rng.integers(args.gap_min, args.gap_max + 1))
        period = args.seg_len + gap
        k = max(1, int(round(desired * T / period)))
        speed = k * period / T
        rgb = np.clip(color_rgb * 1.20, 0, 255).astype(np.uint8)
        bgr = (int(rgb[2]), int(rgb[1]), int(rgb[0]))
        glow = (int(bgr[0] * 0.35), int(bgr[1] * 0.35), int(bgr[2] * 0.35))
        faint = (int(bgr[0] * 0.30), int(bgr[1] * 0.30), int(bgr[2] * 0.30))
        pts = xy.reshape(-1, 1, 2).astype(np.int32)
        cv2.polylines(static_bgr, [pts], True, faint, 1, cv2.LINE_AA)
        lines.append({
            "xy": xy,
            "length": length,
            "speed": speed,
            "period": period,
            "seg_len": args.seg_len,
            "k": k,
            "gap": gap,
            "offset": float(rng.uniform(0.0, period)),
            "color": bgr,
            "glow": glow,
            "idx": i,
        })

    slowest = min(l["speed"] for l in lines)
    for l in lines:
        while l["k"] > 1 and l["speed"] > 2.0 * slowest:
            l["k"] -= 1
            l["speed"] = l["k"] * l["period"] / T
    speeds = np.array([l["speed"] for l in lines])
    print(f"loops={len(lines)} length={min(l['length'] for l in lines):.0f}"
          f"..{max(l['length'] for l in lines):.0f} "
          f"speed={speeds.min():.1f}..{speeds.max():.1f}px/s "
          f"gap={min(l['gap'] for l in lines)}..{max(l['gap'] for l in lines)}px")

    preview_frames = []
    for i in range(args.frames):
        t = T * i / args.frames
        if i == 0:
            frame = render_frame(static_bgr, lines, 0.0, args.glow_blur)
        else:
            sub = []
            for k in range(2):
                tt = t + k * (T / args.frames) * 0.5
                sub.append(render_frame(static_bgr, lines, tt, args.glow_blur).astype(np.float32))
            frame = np.clip(np.mean(sub, axis=0), 0, 255).astype(np.uint8)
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
