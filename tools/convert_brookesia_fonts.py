#!/usr/bin/env python3
"""Convert Brookesia LVGL 4bpp/1bpp font C files to uni_font_t C++ assets."""

from pathlib import Path
import re

ROOT = Path(r"C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree")
MAISON_DIR = ROOT / "components/brookesia_core/systems/base/assets/fonts/maison_neue_book"
MONTSERRAT_DIR = ROOT / "managed_components/lvgl__lvgl/src/font"
GAME_FONTS = [
    ("uni_font_step_pong_80", ROOT / "components/step_pong_app/assets/step_pong_font_digits_80.c", 80, [(48, 57)]),
    ("uni_font_tt_score_100", ROOT / "components/tt_counter_app/assets/tt_counter_font_score_small_100.c", 100, [(48, 57)]),
    ("uni_font_tt_score_140", ROOT / "components/tt_counter_app/assets/tt_counter_font_score_big_140.c", 140, [(48, 57)]),
]

OUT_CPP = Path(r"C:\dev\ESP32\ESP32S3_SmartWatch_60hz\components\uni_ui\assets\brookesia_fonts.cpp")
OUT_H = Path(r"C:\dev\ESP32\ESP32S3_SmartWatch_60hz\components\uni_ui\include\brookesia_fonts.h")

GLYPH_RE = re.compile(
    r"\{\s*\.bitmap_index\s*=\s*(\d+),\s*\.adv_w\s*=\s*(\d+),"
    r"\s*\.box_w\s*=\s*(\d+),\s*\.box_h\s*=\s*(\d+),"
    r"\s*\.ofs_x\s*=\s*(-?\d+),\s*\.ofs_y\s*=\s*(-?\d+)\s*\}"
)
CMAP_RE = re.compile(r"\.range_start\s*=\s*(\d+),\s*\.range_length\s*=\s*(\d+),\s*\.glyph_id_start\s*=\s*(\d+)")

def extract_block(text, marker):
    start = text.find(marker)
    if start < 0:
        raise RuntimeError(f"marker not found: {marker}")
    start = text.find("{", start)
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start + 1:i]
    raise RuntimeError("unterminated block")

def parse_font(path, cps, size):
    text = path.read_text(encoding="utf-8", errors="ignore")
    bpp = int(re.search(r"\.bpp\s*=\s*(\d+)", text).group(1))
    line_height = int(re.search(r"\.line_height\s*=\s*(\d+)", text).group(1))
    base_line = int(re.search(r"\.base_line\s*=\s*(\d+)", text).group(1))
    descs = [tuple(map(int, m.groups())) for m in GLYPH_RE.finditer(extract_block(text, "glyph_dsc[]"))]
    cmap = CMAP_RE.search(text)
    if not cmap:
        raise RuntimeError(f"cmap not found: {path}")
    range_start, range_length, glyph_id_start = map(int, cmap.groups())

    bitmap_text = extract_block(text, "glyph_bitmap[]")
    bitmap = [int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]+)", bitmap_text)]

    glyphs = []
    out = bytearray()
    for cp in cps:
        if cp < range_start or cp >= range_start + range_length:
            continue
        gid = glyph_id_start + cp - range_start
        if gid < 0 or gid >= len(descs):
            continue
        bidx, adv_w, w, h, ofs_x, ofs_y = descs[gid]
        glyph_ofs = len(out)
        if w > 0 and h > 0:
            src = bytearray()
            if bpp == 4:
                nibbles = w * h
                for n in range(nibbles):
                    b = bitmap[bidx + n // 2]
                    src.append((b >> 4) if (n & 1) == 0 else (b & 0x0F))
            elif bpp == 1:
                for n in range(w * h):
                    bit = (bitmap[bidx + n // 8] >> (7 - (n & 7))) & 1
                    src.append(15 if bit else 0)
            else:
                raise RuntimeError(f"unsupported bpp {bpp}")
            for row in range(h):
                for col in range(w):
                    q = src[row * w + col]
                    if (col & 1) == 0:
                        out.append(q << 4)
                    else:
                        out[-1] |= q
        # LVGL ofs_y is relative to baseline. uni_font_t uses line-top coordinates.
        uni_ofs_y = line_height - base_line - h - ofs_y
        if uni_ofs_y < -128 or uni_ofs_y > 127:
            uni_ofs_y = max(-128, min(127, uni_ofs_y))
        glyphs.append((cp, w, h, ofs_x, uni_ofs_y, (adv_w + 8) // 16, glyph_ofs))
    return line_height, base_line, bytes(out), glyphs

def fmt_bytes(data):
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02X}" for b in data[i:i + 16]) + ",")
    return "\n".join(lines) if lines else "    0x00,"

def fmt_glyphs(glyphs):
    return "\n".join(
        "    {%d, %d, %d, %d, %d, %d, %d}," % g for g in glyphs
    )

def main():
    jobs = []
    for size in range(8, 49, 2):
        name = f"uni_font_maison_{size}"
        jobs.append((name, MAISON_DIR / f"esp_brookesia_font_maison_neue_book_{size}.c", size, [(32, 126)]))
    for size in range(8, 45, 2):
        name = f"uni_font_montserrat_{size}"
        jobs.append((name, MONTSERRAT_DIR / f"lv_font_montserrat_{size}.c", size, [(32, 126)]))
    jobs.extend(GAME_FONTS)

    declared = []
    chunks = []
    for name, path, size, ranges in jobs:
        cps = []
        for lo, hi in ranges:
            cps.extend(range(lo, hi + 1))
        line, base, data, glyphs = parse_font(path, cps, size)
        declared.append(name)
        chunks.append(f"static const uint8_t {name}_bitmap[] = {{\n{fmt_bytes(data)}\n}};\n")
        chunks.append(f"static const uni_font_glyph_t {name}_glyphs[] = {{\n{fmt_glyphs(glyphs)}\n}};\n")
        chunks.append(
            f"const uni_font_t {name} = {{{name}_bitmap, {name}_glyphs, "
            f"{len(glyphs)}, {size}, {line - base}, {base}, {line}}};\n"
        )
        print(name, len(glyphs), len(data), "bytes")

    OUT_CPP.parent.mkdir(parents=True, exist_ok=True)
    OUT_H.parent.mkdir(parents=True, exist_ok=True)
    registry = "\n".join(f"    &{name}," for name in declared)
    tail = (
        "\n__attribute__((used)) const uni_font_t *const uni_fonts_brookesia[] = {\n"
        + registry + "\n};\n"
        + "const int uni_fonts_brookesia_count = " + str(len(declared)) + ";\n"
        + "int uni_font_brookesia_count(void) { return uni_fonts_brookesia_count; }\n"
        + "const uni_font_t *uni_font_brookesia_get(int index) {\n"
        + "    if (index < 0 || index >= uni_fonts_brookesia_count) return nullptr;\n"
        + "    return uni_fonts_brookesia[index];\n"
        + "}\n"
    )
    OUT_CPP.write_text('#include "brookesia_fonts.h"\n\n' + "\n".join(chunks) + tail, encoding="ascii", newline="\n")
    header = ['#pragma once', '', '#include "uni_font.h"', '', '#ifdef __cplusplus', 'extern "C" {', '#endif', '']
    header += [f"extern const uni_font_t {name};" for name in declared]
    header += ['', 'extern const uni_font_t *const uni_fonts_brookesia[];',
               'extern const int uni_fonts_brookesia_count;',
               'int uni_font_brookesia_count(void);',
               'const uni_font_t *uni_font_brookesia_get(int index);',
               '', '#ifdef __cplusplus', '}', '#endif', '']
    OUT_H.write_text("\n".join(header), encoding="ascii", newline="\n")

if __name__ == "__main__":
    main()
