#pragma once

#include <stdint.h>

typedef struct {
    uint16_t codepoint;
    uint16_t width;
    uint16_t height;
    int8_t ofs_x;
    int8_t ofs_y;
    uint16_t advance;
    uint32_t bitmap_offset;
} uni_font_glyph_t;

typedef struct {
    const uint8_t *bitmap;
    const uni_font_glyph_t *glyphs;
    int glyph_count;
    int size;
    int ascent;
    int descent;
    int line_height;
} uni_font_t;

#ifdef __cplusplus
extern "C" {
#endif

extern const uni_font_t uni_font_cyr24;
extern const uni_font_t uni_font_cyr36;

#ifdef __cplusplus
}
#endif
