// Host glyph rasterizer used by GDI text (set by the platform layer; NULL = no text).
#pragma once
#include <stdint.h>
typedef struct { int32_t height, weight, italic, charset; char face[64]; } FontDesc;
// width of the string in pixels; *cell_h = line height
extern int (*text_measure)(const FontDesc *f, const uint16_t *s, int n, int *cell_h);
// draw the string with its top-left at (x, y) into an 8-bit coverage buffer (bw x bh, top row first)
extern void (*text_draw)(const FontDesc *f, const uint16_t *s, int n, uint8_t *alpha, int bw, int bh, int x, int y);
