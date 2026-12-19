/* The game's own outlined 8x8 font (the world-map level-name font), read
 * from the user's ROM at start-up so no game art lives in the repository.
 * Latin-1 letters with accents are composed from the ASCII glyphs. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  kDkc1GameFontCell = 10,  /* rows per glyph: 2 accent rows + 8 glyph rows */
  kDkc1GameFontFirst = 0x20,
  kDkc1GameFontLast = 0xFF,
};

typedef struct Dkc1GameGlyph {
  uint8_t fill[kDkc1GameFontCell];  /* bit 7 = leftmost pixel */
  uint8_t line[kDkc1GameFontCell];  /* black outline pixels */
  uint8_t left, width;              /* inked columns; width 0 = blank */
} Dkc1GameGlyph;

/* Decodes the font from a clean USA v1.0 ROM image. Returns false (and
 * leaves the font unavailable) when the bytes do not match. */
bool Dkc1GameFontLoad(const uint8_t *rom, size_t rom_size);
bool Dkc1GameFontReady(void);
/* Glyph for a Latin-1 code point; anything else gives '?'. */
const Dkc1GameGlyph *Dkc1GameFontGlyph(int code_point);
