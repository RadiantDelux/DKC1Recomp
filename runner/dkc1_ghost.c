#include "dkc1_ghost.h"

#include <math.h>
#include <stdio.h>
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

/* One pose's header, pieces and tiles at file offset st. */
static Frame *DecodeAt(size_t st) {
  if (!s_rom || st + 8 > s_rom_size) return NULL;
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

static Frame *Decode(uint16_t pose) {
  const size_t t = kPoseTable + pose;
  if (!s_rom || t + 4 > s_rom_size) return NULL;
  const uint16_t addr = (uint16_t)(s_rom[t] | s_rom[t + 1] << 8);
  const uint8_t bank = s_rom[t + 2];
  if (bank < 0xc0) return NULL;
  return DecodeAt(((size_t)(bank & 0x3f) << 16) | addr);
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

static uint32_t Rgb(unsigned c) {
  const unsigned r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
  return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

/* Fifteen BGR555 colours from the ROM. palette: a pointer in bank $BC; 0 or a
 * bad one gives the Kong's own. */
static bool RomPalette(int kong, uint16_t palette, uint16_t out[15]) {
  size_t at = kong == 2 ? kDiddyPalette : kDonkeyPalette;
  if (palette >= 0x8000 && palette <= 0xffff - 30) at = 0x3c0000u | palette;
  if (!s_rom || at + 30 > s_rom_size) return false;
  for (int i = 0; i < 15; i++)
    out[i] = (uint16_t)(s_rom[at + i * 2] | s_rom[at + i * 2 + 1] << 8);
  return true;
}

static void Blit(uint8_t *pixels, size_t pitch, int width, int height, int x,
                 int y, const Frame *f, bool flip, const uint32_t pal[16],
                 int alpha) {
  if (alpha <= 0) return;
  if (alpha > 255) alpha = 255;
  const unsigned a = (unsigned)alpha, inv = 255 - a;
  for (int fy = 0; fy < f->h; fy++) {
    const int sy = y + f->y0 + fy;
    if (sy < 0 || sy >= height) continue;
    uint32_t *row = (uint32_t *)(pixels + (size_t)sy * pitch);
    for (int fx = 0; fx < f->w; fx++) {
      const uint8_t c = f->px[(size_t)fy * f->w + fx];
      if (!c) continue;
      /* A flipped sprite mirrors around the actor position. */
      const int sx = flip ? x - (f->x0 + fx) - 1 : x + f->x0 + fx;
      if (sx < 0 || sx >= width) continue;
      const uint32_t s = pal[c], d = row[sx];
      const uint32_t r = (((s >> 16) & 255) * a + ((d >> 16) & 255) * inv) / 255;
      const uint32_t g = (((s >> 8) & 255) * a + ((d >> 8) & 255) * inv) / 255;
      const uint32_t b = ((s & 255) * a + (d & 255) * inv) / 255;
      row[sx] = (d & 0xff000000u) | r << 16 | g << 8 | b;
    }
  }
}

void Dkc1GhostDraw(uint8_t *pixels, size_t pitch, int width, int height,
                   int x, int y, uint16_t pose, bool facing_left, int kong,
                   uint16_t palette, int alpha) {
  const Frame *f = Get(pose);
  uint16_t raw[15];
  uint32_t pal[16] = {0};
  if (!f || !RomPalette(kong, palette, raw)) return;
  for (int i = 0; i < 15; i++) pal[i + 1] = Rgb(raw[i]);
  Blit(pixels, pitch, width, height, x, y, f, facing_left, pal, alpha);
}

/* Each pixel is the mean of the up to four it stands for; fewer than two and
 * it stays clear. */
static void BlitHalf(uint32_t *pixels, int width, int height, int x, int y,
                     const Frame *f, bool flip, const uint32_t pal[16]) {
  const int left = flip ? x - f->x0 - f->w : x + f->x0, top = y + f->y0;
  for (int sy = top >> 1; sy <= (top + f->h - 1) >> 1; sy++) {
    if (sy < 0 || sy >= height) continue;
    for (int sx = left >> 1; sx <= (left + f->w - 1) >> 1; sx++) {
      if (sx < 0 || sx >= width) continue;
      unsigned r = 0, g = 0, b = 0, n = 0;
      for (int k = 0; k < 4; k++) {
        const int fy = sy * 2 + (k >> 1) - top;
        int fx = sx * 2 + (k & 1) - left;
        if (fx < 0 || fy < 0 || fx >= f->w || fy >= f->h) continue;
        if (flip) fx = f->w - 1 - fx;
        const uint8_t c = f->px[(size_t)fy * f->w + (size_t)fx];
        if (!c) continue;
        r += (pal[c] >> 16) & 255; g += (pal[c] >> 8) & 255; b += pal[c] & 255;
        n++;
      }
      if (n >= 2) pixels[sy * width + sx] = (r / n) << 16 | (g / n) << 8 | (b / n);
    }
  }
}

void Dkc1GhostDrawHalf(uint32_t *pixels, int width, int height, int x, int y,
                       uint16_t pose, bool flip, uint16_t palette) {
  const Frame *f = Get(pose);
  uint16_t raw[15];
  uint32_t pal[16] = {0};
  if (!f || palette < 0x8000 || !RomPalette(1, palette, raw)) return;
  for (int i = 0; i < 15; i++) pal[i + 1] = Rgb(raw[i]);
  BlitHalf(pixels, width, height, x, y, f, flip, pal);
}

/* ------------------------------------------------------------------------ */
/* Character skins                                                           */

/* ghosts.bin, little-endian: "DKGS", version, reserved byte, u16 skin count;
 * per skin: u8 id length, id, 15 x u16 BGR555 colours, u16 picture count;
 * per picture, in ascending number: u16 number, i16 x0, i16 y0 (from the
 * point the skin stands on), u8 width, u8 height, then the pixels, two to a
 * byte, low nibble first, rows packed together. */
typedef struct SkinFrame {
  uint16_t number;
  Frame frame;             /* px stays NULL until the picture is drawn */
  const uint8_t *packed;
} SkinFrame;
typedef struct Skin {
  char id[32];
  uint16_t colours[15];
  SkinFrame *frames;
  int frame_count;
} Skin;
enum { kMaxSkinFiles = 16, kMaxSkins = 256, kMaxSkinFile = 64 << 20 };
static uint8_t *s_skin_files[kMaxSkinFiles];
static int s_skin_file_count;
static Skin s_skins[kMaxSkins];
static int s_skin_count;

void Dkc1GhostSkinsFree(void) {
  for (int i = 0; i < s_skin_count; i++) {
    for (int k = 0; k < s_skins[i].frame_count; k++) free(s_skins[i].frames[k].frame.px);
    free(s_skins[i].frames);
  }
  for (int i = 0; i < s_skin_file_count; i++) free(s_skin_files[i]);
  memset(s_skins, 0, sizeof s_skins);
  s_skin_count = s_skin_file_count = 0;
}

static Skin *FindSkin(const char *id) {
  for (int i = 0; id && *id && i < s_skin_count; i++)
    if (strcmp(s_skins[i].id, id) == 0) return &s_skins[i];
  return NULL;
}

static unsigned U16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

int Dkc1GhostSkinsLoad(const char *path) {
  if (s_skin_file_count == kMaxSkinFiles) return 0;
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  fseek(f, 0, SEEK_END);
  const long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *data = size > 8 && size <= kMaxSkinFile ? malloc((size_t)size) : NULL;
  const bool ok = data && fread(data, 1, (size_t)size, f) == (size_t)size;
  fclose(f);
  if (!ok || memcmp(data, "DKGS", 4) != 0 || data[4] != 1) {
    free(data);
    return 0;
  }
  s_skin_files[s_skin_file_count++] = data;
  const uint8_t *p = data + 8, *end = data + size;
  int added = 0;
  for (unsigned n = U16(data + 6); n > 0 && s_skin_count < kMaxSkins; n--) {
    if (end - p < 1 || end - p < 1 + p[0] + 32) break;
    const unsigned len = p[0];
    if (!len || len >= sizeof s_skins[0].id) break;
    Skin skin = {0};
    memcpy(skin.id, p + 1, len);
    p += 1 + len;
    for (int i = 0; i < 15; i++, p += 2) skin.colours[i] = (uint16_t)U16(p);
    const unsigned count = U16(p);
    p += 2;
    skin.frames = calloc(count ? count : 1, sizeof *skin.frames);
    bool whole = skin.frames != NULL;
    for (unsigned k = 0; whole && k < count; k++) {
      if (end - p < 8) { whole = false; break; }
      SkinFrame *sf = &skin.frames[k];
      sf->number = (uint16_t)U16(p);
      sf->frame.x0 = (int16_t)U16(p + 2);
      sf->frame.y0 = (int16_t)U16(p + 4);
      sf->frame.w = p[6];
      sf->frame.h = p[7];
      sf->packed = p + 8;
      const size_t bytes = ((size_t)p[6] * p[7] + 1) / 2;
      if ((size_t)(end - sf->packed) < bytes ||
          (k && sf->number <= skin.frames[k - 1].number)) { whole = false; break; }
      p = sf->packed + bytes;
    }
    if (!whole) { free(skin.frames); break; }
    skin.frame_count = (int)count;
    if (FindSkin(skin.id)) { free(skin.frames); continue; } /* first one wins */
    s_skins[s_skin_count++] = skin;
    added++;
  }
  return added;
}

static const Frame *SkinPicture(const Skin *skin, uint16_t number) {
  int lo = 0, hi = skin->frame_count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    SkinFrame *sf = &skin->frames[mid];
    if (sf->number < number) lo = mid + 1;
    else if (sf->number > number) hi = mid - 1;
    else {
      if (!sf->frame.px) {
        const size_t n = (size_t)sf->frame.w * sf->frame.h;
        sf->frame.px = malloc(n ? n : 1);
        if (!sf->frame.px) return NULL;
        for (size_t i = 0; i < n; i++)
          sf->frame.px[i] = i & 1 ? sf->packed[i / 2] >> 4 : sf->packed[i / 2] & 15;
      }
      return &sf->frame;
    }
  }
  return NULL;
}

bool Dkc1GhostSkinBounds(const char *id, uint16_t frame, int *x0, int *y0,
                         int *x1, int *y1) {
  const Skin *skin = FindSkin(id);
  const Frame *f = skin ? SkinPicture(skin, frame) : NULL;
  if (!f) return false;
  *x0 = f->x0;
  *y0 = f->y0;
  *x1 = f->x0 + f->w;
  *y1 = f->y0 + f->h;
  return true;
}

/* How much dimmer the palette `now` is than `day`, per channel in 1/256. The
 * same rule as the skin mods: overall brightness, plus a mild tint. */
static void Dimming(const uint16_t day[15], const uint16_t now[15], int gain[3]) {
  static const int kWeight[3] = {30, 59, 11};
  int was[3] = {0}, is[3] = {0};
  long all_was = 0, all_is = 0;
  for (int i = 0; i < 15; i++)
    for (int c = 0; c < 3; c++) {
      was[c] += (day[i] >> (5 * c)) & 31;
      is[c] += (now[i] >> (5 * c)) & 31;
    }
  for (int c = 0; c < 3; c++) {
    all_was += (long)kWeight[c] * was[c];
    all_is += (long)kWeight[c] * is[c];
  }
  const int overall = (int)(all_is * 256 / (all_was ? all_was : 1));
  for (int c = 0; c < 3; c++) {
    const int own = is[c] * 256 / (was[c] ? was[c] : 1);
    const int low = overall * 3 / 4, high = overall * 5 / 4;
    gain[c] = own < low ? low : own > high ? high : own;
  }
}

static const Frame *SkinReady(const char *id, uint16_t frame, int kong,
                              uint16_t palette, uint32_t pal[16]) {
  const Skin *skin = FindSkin(id);
  const Frame *f = skin ? SkinPicture(skin, frame) : NULL;
  if (!f) return NULL;
  int gain[3] = {256, 256, 256};
  uint16_t day[15], now[15];
  /* $BC:849A and $BC:8422: the palettes of the Kong in front, in daylight. */
  if (palette && RomPalette(kong, kong == 2 ? 0x8422 : 0x849a, day) &&
      RomPalette(kong, palette, now))
    Dimming(day, now, gain);
  pal[0] = 0;
  for (int i = 0; i < 15; i++) {
    unsigned c = 0;
    for (int k = 0; k < 3; k++) {
      int v = (((skin->colours[i] >> (5 * k)) & 31) * gain[k] + 128) / 256;
      if (v > 31) v = 31;
      c |= (unsigned)v << (5 * k);
    }
    pal[i + 1] = Rgb(c);
  }
  return f;
}

bool Dkc1GhostSkinDraw(uint8_t *pixels, size_t pitch, int width, int height,
                       int x, int y, const char *id, uint16_t frame,
                       bool facing_left, int kong, uint16_t palette, int alpha) {
  uint32_t pal[16];
  const Frame *f = SkinReady(id, frame, kong, palette, pal);
  if (!f) return false;
  Blit(pixels, pitch, width, height, x, y, f, facing_left, pal, alpha);
  return true;
}

bool Dkc1GhostSkinDrawHalf(uint32_t *pixels, int width, int height, int x, int y,
                           const char *id, uint16_t frame, bool flip, int kong,
                           uint16_t palette) {
  uint32_t pal[16];
  const Frame *f = SkinReady(id, frame, kong, palette, pal);
  if (!f) return false;
  BlitHalf(pixels, width, height, x, y, f, flip, pal);
  return true;
}

/* ---- The golden banana ---------------------------------------------------- */

enum {
  kGiantBananaPose = 0x33c0c6,    /* $F3:C0C6, sprite $74's only pose */
  kGiantBananaPalette = 0x3c885a, /* $BC:885A, its palette (DATA_B59013) */
};

/* A colour's brightness on a gold ramp, dark brown to pale gold. */
static uint32_t Gold(unsigned bgr555) {
  static const struct { float at; uint8_t r, g, b; } ramp[] = {
      {0.00f, 48, 22, 0},    {0.20f, 110, 60, 0},   {0.42f, 190, 118, 8},
      {0.62f, 236, 170, 24}, {0.78f, 255, 212, 64}, {0.90f, 255, 240, 150},
      {1.00f, 255, 252, 220}};
  const unsigned r = bgr555 & 31, g = (bgr555 >> 5) & 31, b = (bgr555 >> 10) & 31;
  const float l = (0.30f * (float)(r << 3 | r >> 2) + 0.59f * (float)(g << 3 | g >> 2) +
                   0.11f * (float)(b << 3 | b >> 2)) / 255.0f;
  size_t i = 1;
  while (i + 1 < sizeof ramp / sizeof *ramp && l > ramp[i].at) i++;
  float t = (l - ramp[i - 1].at) / (ramp[i].at - ramp[i - 1].at);
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  const uint32_t R = (uint32_t)(ramp[i - 1].r + (ramp[i].r - ramp[i - 1].r) * t);
  const uint32_t G = (uint32_t)(ramp[i - 1].g + (ramp[i].g - ramp[i - 1].g) * t);
  const uint32_t B = (uint32_t)(ramp[i - 1].b + (ramp[i].b - ramp[i - 1].b) * t);
  return R << 16 | G << 8 | B;
}

bool Dkc1GoldenBananaSheet(uint32_t **out, int *out_w, int *out_h) {
  enum { kSize = kDkc1GoldenBananaFrame, kSub = 4 };
  *out = NULL;
  Frame *f = DecodeAt(kGiantBananaPose);
  if (!f) return false;
  if (kGiantBananaPalette + 30 > s_rom_size) { free(f->px); free(f); return false; }
  uint32_t gold[16] = {0};
  for (int i = 0; i < 15; i++)
    gold[i + 1] = Gold((unsigned)(s_rom[kGiantBananaPalette + i * 2] |
                                  s_rom[kGiantBananaPalette + i * 2 + 1] << 8));
  const int W = kSize * 8, H = kSize * 2;
  uint32_t *px = calloc((size_t)W * H, sizeof *px);
  if (!px) { free(f->px); free(f); return false; }
  const float scale = (float)kSize / (float)(f->w > f->h ? f->w : f->h);
  const float sw = (float)f->w * scale, sh = (float)f->h * scale;
  for (int n = 0; n < 16; n++) {
    /* A turn: the picture narrows with the cosine and is mirrored for the
     * far side, a little darker edge-on. */
    const float c = cosf(6.2831853f * (float)n / 16.0f);
    const float k = fabsf(c) > 0.22f ? fabsf(c) : 0.22f;
    const float bright = 0.72f + 0.28f * fabsf(c);
    const float fw = sw * k;
    for (int y = 0; y < kSize; y++)
      for (int x = 0; x < kSize; x++) {
        unsigned r = 0, g = 0, b = 0, hits = 0;
        for (int sy = 0; sy < kSub; sy++)
          for (int sx = 0; sx < kSub; sx++) {
            float u = ((float)x + (sx + 0.5f) / kSub - ((float)kSize - fw) / 2) / fw;
            const float v = ((float)y + (sy + 0.5f) / kSub - ((float)kSize - sh)) / sh;
            if (c < 0) u = 1 - u;
            if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
            const uint8_t i = f->px[(size_t)(v * f->h) * f->w + (size_t)(u * f->w)];
            if (!i) continue;
            r += gold[i] >> 16; g += (gold[i] >> 8) & 255; b += gold[i] & 255;
            hits++;
          }
        if (hits * 2 < kSub * kSub) continue;
        const uint32_t R = (uint32_t)((float)(r / hits) * bright);
        const uint32_t G = (uint32_t)((float)(g / hits) * bright);
        const uint32_t B = (uint32_t)((float)(b / hits) * bright);
        px[(size_t)((n / 8) * kSize + y) * W + (size_t)((n % 8) * kSize + x)] =
            0xff000000u | R << 16 | G << 8 | B;
      }
  }
  free(f->px);
  free(f);
  *out = px;
  *out_w = W;
  *out_h = H;
  return true;
}
