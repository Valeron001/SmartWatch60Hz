#pragma once

#include <stdint.h>

typedef struct {
    int16_t ofs_x;
    int16_t ofs_y;
    uint16_t advance;
    uint16_t w;
    uint16_t h;
    const uint8_t *mask;
} slip_glyph_t;

extern const slip_glyph_t slip_glyphs[11];
