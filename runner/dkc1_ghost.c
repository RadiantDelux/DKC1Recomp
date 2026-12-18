#include "dkc1_ghost.h"

#include <stdlib.h>
#include <string.h>

#include "dkc1_baby_kong_layout.h"

enum {
  kPoseTable = 0x3bcc9c, /* $BB:CC9C, HiROM */
  kPoseLimit = 0x4000,   /* $0D11 values are multiples of 4 below this */
  /* 15 BGR555 colours each (colour 0 is clear), the ones the game puts in
   * the Kongs' OBJ palette rows; matched byte for byte against CGRAM. */
  kDonkeyPalette = 0x39b785, /* $F9:B785 */
  kDiddyPalette = 0x3c8440,  /* $FC:8440 */
};

typedef struct Frame {
  int16_t x0, y0;
  uint16_t w, h;
  uint8_t *px; /* colour indices, 0 = clear */
} Frame;

static const uint8_t *s_rom;
static size_t s_rom_size;
static Frame *s_frames[kPoseLimit / 4];
static Frame s_bad; /* marks poses that did not decode */

void Dkc1GhostSetRom(const uint8_t *rom, size_t size) {
  Dkc1GhostFree();
  s_rom = rom;
  s_rom_size = size;
}

void Dkc1GhostFree(void) {
  for (size_t i = 0; i < sizeof s_frames / sizeof *s_frames; i++) {
    if (s_frames[i] && s_frames[i] != &s_bad) {
      free(s_frames[i]->px);
      free(s_frames[i]);
    }
    s_frames[i] = NULL;
  }
}

static uint8_t TilePixel(const uint8_t *tile, int x, int y) {
  const int sh = 7 - x;
  return (uint8_t)(((tile[y * 2] >> sh) & 1) | (((tile[y * 2 + 1] >> sh) & 1) << 1) |
                   (((tile[16 + y * 2] >> sh) & 1) << 2) |
                   (((tile[17 + y * 2] >> sh) & 1) << 3));
}

static Frame *Decode(uint16_t pose) {
  const size_t t = kPoseTable + pose;
  if (!s_rom || t + 4 > s_rom_size) return NULL;
  const uint16_t addr = (uint16_t)(s_rom[t] | s_rom[t + 1] << 8);
  const uint8_t bank = s_rom[t + 2];
  if (bank < 0xc0) return NULL;
  const size_t st = ((size_t)(bank & 0x3f) << 16) | addr;
  if (st + 8 > s_rom_size) return NULL;
  const uint8_t *h = s_rom + st;
  const unsigned large = h[0], small = h[1], small_start = h[2];
  const unsigned extra = h[3], extra_start = h[4];
  const unsigned dma1 = h[5], dma2_start = h[6], dma2 = h[7];
  const unsigned pieces = large + small + extra;
  if (!pieces || pieces > 64 || large * 4 + small + extra != dma1 + dma2) return NULL;
  const size_t gfx = st + 8 + pieces * 2;
  if (gfx + (size_t)(dma1 + dma2) * 32 > s_rom_size) return NULL;
  int x0 = 1 << 14, y0 = 1 << 14, x1 = -(1 << 14), y1 = -(1 << 14);
  for (unsigned i = 0; i < pieces; i++) {
    const int x = (int)h[8 + i * 2] - 0x80, y = (int)h[9 + i * 2] - 0x80;
    const int size = i < large ? 16 : 8;
    if (x < x0) x0 = x;
    if (y < y0) y0 = y;
    if (x + size > x1) x1 = x + size;
    if (y + size > y1) y1 = y + size;
  }
  Frame *f = calloc(1, sizeof *f);
  if (!f) return NULL;
  f->x0 = (int16_t)x0;
  f->y0 = (int16_t)y0;
  f->w = (uint16_t)(x1 - x0);
  f->h = (uint16_t)(y1 - y0);
  f->px = calloc((size_t)f->w * f->h, 1);
  if (!f->px) { free(f); return NULL; }
  for (unsigned i = 0; i < pieces; i++) {
    const int px = (int)h[8 + i * 2] - 0x80, py = (int)h[9 + i * 2] - 0x80;
    const unsigned tiles = i < large ? 4 : 1;
    for (unsigned k = 0; k < tiles; k++) {
      unsigned v;
      if (i < large) v = Dkc1BabyKongLargeTile(i, k & 1, k >> 1);
      else if (i < large + small) v = small_start + i - large;
      else v = extra_start + i - large - small;
      unsigned src;
      if (!Dkc1BabyKongResolveTile((uint8_t)dma1, (uint8_t)dma2_start, (uint8_t)dma2, v, &src)) {
        free(f->px);
        free(f);
        return NULL;
      }
      const uint8_t *tile = s_rom + gfx + src * 32;
      const int tx = px + (int)(k & 1) * 8 - x0, ty = py + (int)(k >> 1) * 8 - y0;
      for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
          const uint8_t c = TilePixel(tile, x, y);
          if (c) f->px[(size_t)(ty + y) * f->w + (size_t)(tx + x)] = c;
        }
    }
  }
  return f;
}

static const Frame *Get(uint16_t pose) {
  if (pose >= kPoseLimit || (pose & 3)) return NULL;
  Frame **slot = &s_frames[pose / 4];
  if (!*slot) {
    Frame *f = Decode(pose);
    *slot = f ? f : &s_bad;
  }
  return *slot == &s_bad ? NULL : *slot;
}

bool Dkc1GhostBounds(uint16_t pose, int *x0, int *y0, int *x1, int *y1) {
  const Frame *f = Get(pose);
  if (!f) return false;
  *x0 = f->x0;
  *y0 = f->y0;
  *x1 = f->x0 + f->w;
  *y1 = f->y0 + f->h;
  return true;
}

void Dkc1GhostDraw(uint8_t *pixels, size_t pitch, int width, int height,
                   int x, int y, uint16_t pose, bool facing_left, int kong,
                   int alpha) {
  const Frame *f = Get(pose);
  if (!f || alpha <= 0) return;
  if (alpha > 255) alpha = 255;
  const size_t pal_at = kong == 2 ? kDiddyPalette : kDonkeyPalette;
  if (pal_at + 30 > s_rom_size) return;
  uint32_t pal[16];
  for (int i = 1; i < 16; i++) {
    const unsigned c = s_rom[pal_at + (i - 1) * 2] | s_rom[pal_at + (i - 1) * 2 + 1] << 8;
    const unsigned r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    pal[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
  }
  const unsigned a = (unsigned)alpha, inv = 255 - a;
  for (int fy = 0; fy < f->h; fy++) {
    const int sy = y + f->y0 + fy;
    if (sy < 0 || sy >= height) continue;
    uint32_t *row = (uint32_t *)(pixels + (size_t)sy * pitch);
    for (int fx = 0; fx < f->w; fx++) {
      const uint8_t c = f->px[(size_t)fy * f->w + fx];
      if (!c) continue;
      /* A flipped sprite mirrors around the actor position. */
      const int sx = facing_left ? x - (f->x0 + fx) - 1 : x + f->x0 + fx;
      if (sx < 0 || sx >= width) continue;
      const uint32_t s = pal[c], d = row[sx];
      const uint32_t r = (((s >> 16) & 255) * a + ((d >> 16) & 255) * inv) / 255;
      const uint32_t g = (((s >> 8) & 255) * a + ((d >> 8) & 255) * inv) / 255;
      const uint32_t b = ((s & 255) * a + (d & 255) * inv) / 255;
      row[sx] = (d & 0xff000000u) | r << 16 | g << 8 | b;
    }
  }
}
