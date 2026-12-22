#pragma once
/* Menu textures read at run time from the user's own Donkey Kong 64 (USA)
 * ROM. Nothing from DK64 is stored in the repository, the build or any save
 * file: the ROM is read, verified, the few textures below are decoded into
 * memory and the ROM buffer is freed. Without the ROM every lookup returns
 * NULL and the menus keep their plain look. See docs/DK64_MENUS.md. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  kDk64TexWood,         /* 320x240 wooden planks (2D table 14, #46) */
  kDk64TexStone,        /* 320x240 stone and columns (table 14, #45) */
  kDk64TexPlank,        /* 32x64 plank tile for panels (table 25, #3) */
  kDk64TexArrowFirst,   /* 32x16 flashing arrow, 11 frames (table 14, #131-141) */
  kDk64TexArrowLast = kDk64TexArrowFirst + 10,
  kDk64TexFontFirst,    /* 76x24 strips of the menu font (table 14, #6-18) */
  kDk64TexFontLast = kDk64TexFontFirst + 12,
  kDk64TexCount,
};

/* DK64's menu font: yellow-to-green capitals, digits and some punctuation,
 * 24 pixels tall. A glyph is a column range of one font strip. */
enum { kDk64FontHeight = 24 };
typedef struct Dkc1Dk64Glyph {
  const struct Dkc1Dk64Texture *strip;
  int x, w;
} Dkc1Dk64Glyph;

struct Dkc1Dk64Texture {
  int w, h;
  const uint32_t *px; /* 0xAARRGGBB, straight alpha */
};
typedef struct Dkc1Dk64Texture Dkc1Dk64Texture;

/* Loads a .z64/.n64/.v64 ROM, or the first ROM inside a .zip. Returns false
 * with a message for anything but the retail USA image. */
bool Dkc1Dk64Load(const char *path, char *error, size_t error_size);
bool Dkc1Dk64Ready(void);
const Dkc1Dk64Texture *Dkc1Dk64Get(int id);
/* The glyph for c (letters in either case), or NULL when the font has none
 * or the ROM is not loaded. */
const Dkc1Dk64Glyph *Dkc1Dk64FontGlyph(char c);
void Dkc1Dk64Free(void);

/* Looks in each folder for a file whose name contains "Donkey Kong 64" or
 * "DK64" (any case) with one of the extensions above. Writes the first match
 * to out and returns true. */
bool Dkc1Dk64Find(const char *const *dirs, int dir_count, char *out,
                  size_t out_size);
