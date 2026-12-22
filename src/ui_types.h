#pragma once
#include <stdint.h>
struct Glyph {
  uint16_t code;
  uint8_t w, h;
  int8_t ox, oy;
  uint8_t advance;
  uint32_t offset;
};
struct Font {
  const uint8_t *data;
  const Glyph *glyphs;
  int count;
};
