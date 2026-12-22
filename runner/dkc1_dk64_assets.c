/* Donkey Kong 64 menu textures from the user's ROM (see the header).
 *
 * DK64 USA keeps its assets behind a pointer table at ROM $101C50: 32 table
 * offsets, then 32 entry counts. Entry k of a table is a 32-bit offset from
 * $101C50 (bit 31 set: a copy of the entry its low bits name); its size runs
 * to entry k+1. Texture entries are gzip streams of raw N64 texels. The
 * menu set below is RGBA5551. */
#include "dkc1_dk64_assets.h"

#include "sha256.h"
#include "stb_image.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <io.h>
#else
#include <dirent.h>
#endif

enum {
  kRomSize = 32 * 1024 * 1024,
  kPointerTable = 0x101c50,
  kTableCount = 32,
};

/* sha256 of the big-endian (.z64) retail USA image. */
static const uint8_t kRomSha256[32] = {
    0xb6, 0x34, 0x7d, 0x9f, 0x1f, 0x75, 0xd3, 0x8a, 0x88, 0xd8, 0x29,
    0xb4, 0xf8, 0x0b, 0x1a, 0xcf, 0x0d, 0x93, 0x34, 0x41, 0x70, 0xa5,
    0xfb, 0xe9, 0x54, 0x6c, 0x48, 0x4d, 0xae, 0x41, 0x6c, 0xe3};

typedef struct TextureSpec {
  uint8_t table;
  uint16_t index;
  uint16_t w, h;
} TextureSpec;

static const TextureSpec kSpecs[kDk64TexCount] = {
    [kDk64TexWood] = {14, 46, 320, 240},
    [kDk64TexStone] = {14, 45, 320, 240},
    [kDk64TexPlank] = {25, 3, 32, 64},
    [kDk64TexArrowFirst + 0] = {14, 131, 32, 16},
    [kDk64TexArrowFirst + 1] = {14, 132, 32, 16},
    [kDk64TexArrowFirst + 2] = {14, 133, 32, 16},
    [kDk64TexArrowFirst + 3] = {14, 134, 32, 16},
    [kDk64TexArrowFirst + 4] = {14, 135, 32, 16},
    [kDk64TexArrowFirst + 5] = {14, 136, 32, 16},
    [kDk64TexArrowFirst + 6] = {14, 137, 32, 16},
    [kDk64TexArrowFirst + 7] = {14, 138, 32, 16},
    [kDk64TexArrowFirst + 8] = {14, 139, 32, 16},
    [kDk64TexArrowFirst + 9] = {14, 140, 32, 16},
    [kDk64TexArrowFirst + 10] = {14, 141, 32, 16},
#define FONT_STRIP(n) [kDk64TexFontFirst + (n)] = {14, 6 + (n), 76, 24}
    FONT_STRIP(0), FONT_STRIP(1), FONT_STRIP(2), FONT_STRIP(3), FONT_STRIP(4),
    FONT_STRIP(5), FONT_STRIP(6), FONT_STRIP(7), FONT_STRIP(8), FONT_STRIP(9),
    FONT_STRIP(10), FONT_STRIP(11), FONT_STRIP(12),
#undef FONT_STRIP
};

/* The font strips' glyphs, left to right, strip after strip; glyphs are
 * separated by fully transparent columns. 0 marks a controller-button or
 * symbol glyph no text uses: R, START, L, A, B, Z, four arrows, (c),
 * infinity and the inverted marks. */
static const char kFontOrder[] = {
    'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', ',', '.', 0, 'I', 'J', 'K', 'L',
    'M', 'N', 'O', ':', 'P', 'Q', 'R', 'S', 0, 'T', 'U', 'V', 'W', 'X', 'Y', 0,
    'Z', '!', '-', '\'', '?', 0, '%', '&', 0, 0, '0', '1', '2', '3', '4', '5',
    '6', '7', '8', '9', 0, 0, 0, 0, 0, 0, 0, 0};
static Dkc1Dk64Glyph s_glyphs[128];

static Dkc1Dk64Texture s_tex[kDk64TexCount];
static uint32_t *s_pixels[kDk64TexCount];
static bool s_ready;

static void SetError(char *error, size_t size, const char *text) {
  if (error && size) snprintf(error, size, "%s", text);
}

static uint32_t Be32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static uint32_t Le32(const uint8_t *p) {
  return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
static uint16_t Le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static uint8_t *ReadFile(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  uint8_t *data = NULL;
  if (fseek(f, 0, SEEK_END) == 0) {
    const long n = ftell(f);
    if (n > 0 && n <= 256L * 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0) {
      data = malloc((size_t)n);
      if (data && fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        data = NULL;
      }
      if (data) *size = (size_t)n;
    }
  }
  fclose(f);
  return data;
}

static bool HasRomExtension(const char *name, size_t len) {
  static const char *const kExt[] = {".z64", ".n64", ".v64"};
  if (len < 4) return false;
  for (size_t i = 0; i < 3; i++) {
    bool same = true;
    for (int k = 0; k < 4; k++)
      if (tolower((unsigned char)name[len - 4 + k]) != kExt[i][k]) same = false;
    if (same) return true;
  }
  return false;
}

/* The first ROM-named, deflated or stored member of a zip archive, via the
 * central directory (local headers may defer their sizes). */
static uint8_t *UnzipRom(const uint8_t *zip, size_t size, size_t *out_size) {
  if (size < 22) return NULL;
  size_t eocd = size - 22;
  const size_t floor = size > 22 + 65535 ? size - 22 - 65535 : 0;
  while (Le32(zip + eocd) != 0x06054b50u) {
    if (eocd == floor) return NULL;
    eocd--;
  }
  const uint16_t entries = Le16(zip + eocd + 10);
  size_t p = Le32(zip + eocd + 16);
  for (uint16_t e = 0; e < entries; e++) {
    if (p + 46 > size || Le32(zip + p) != 0x02014b50u) return NULL;
    const uint16_t method = Le16(zip + p + 10);
    const uint32_t csize = Le32(zip + p + 20), usize = Le32(zip + p + 24);
    const uint16_t name_len = Le16(zip + p + 28), extra = Le16(zip + p + 30),
                   comment = Le16(zip + p + 32);
    const uint32_t local = Le32(zip + p + 42);
    const char *name = (const char *)zip + p + 46;
    p += 46u + name_len + extra + comment;
    if (p > size || !HasRomExtension(name, name_len) || usize != kRomSize)
      continue;
    if ((size_t)local + 30 > size || Le32(zip + local) != 0x04034b50u) return NULL;
    const size_t data = (size_t)local + 30 + Le16(zip + local + 26) +
                        Le16(zip + local + 28);
    if (data + csize > size) return NULL;
    if (method == 0) {
      uint8_t *out = malloc(usize);
      if (!out) return NULL;
      memcpy(out, zip + data, usize);
      *out_size = usize;
      return out;
    }
    if (method != 8) return NULL;
    int n = 0;
    char *out = stbi_zlib_decode_noheader_malloc((const char *)zip + data,
                                                 (int)csize, &n);
    if (!out || (uint32_t)n != usize) {
      free(out);
      return NULL;
    }
    *out_size = (size_t)n;
    return (uint8_t *)out;
  }
  return NULL;
}

/* .n64 is little-endian words, .v64 byte-swapped halfwords. */
static bool NormalizeByteOrder(uint8_t *rom, size_t size) {
  const uint32_t magic = Be32(rom);
  if (magic == 0x80371240u) return true;
  if (magic == 0x37804012u) {
    for (size_t i = 0; i + 1 < size; i += 2) {
      const uint8_t t = rom[i];
      rom[i] = rom[i + 1];
      rom[i + 1] = t;
    }
    return true;
  }
  if (magic == 0x40123780u) {
    for (size_t i = 0; i + 3 < size; i += 4) {
      uint8_t t = rom[i];
      rom[i] = rom[i + 3];
      rom[i + 3] = t;
      t = rom[i + 1];
      rom[i + 1] = rom[i + 2];
      rom[i + 2] = t;
    }
    return true;
  }
  return false;
}

/* Decompressed bytes of one pointer-table entry, or NULL. */
static uint8_t *Entry(const uint8_t *rom, int table, int index, int *out_len) {
  const uint32_t base = Be32(rom + kPointerTable + table * 4) + kPointerTable;
  const uint32_t count = Be32(rom + kPointerTable + kTableCount * 4 + table * 4);
  if ((uint32_t)index >= count || base + (count + 1) * 4 > kRomSize) return NULL;
  uint32_t raw = Be32(rom + base + index * 4);
  if (raw & 0x80000000u) {
    index = (int)(raw & 0x7fff);
    if ((uint32_t)index >= count) return NULL;
    raw = Be32(rom + base + index * 4);
  }
  const uint32_t start = (raw & 0x7fffffffu) + kPointerTable;
  const uint32_t end = (Be32(rom + base + (index + 1) * 4) & 0x7fffffffu) +
                       kPointerTable;
  if (end <= start || end > kRomSize) return NULL;
  const uint8_t *g = rom + start;
  const size_t len = end - start;
  if (len < 18 || g[0] != 0x1f || g[1] != 0x8b || g[2] != 8) return NULL;
  size_t p = 10;
  const uint8_t flags = g[3];
  if (flags & 4) p += 2 + (size_t)(g[p] | g[p + 1] << 8);
  if (flags & 8) while (p < len && g[p++]) {}
  if (flags & 16) while (p < len && g[p++]) {}
  if (flags & 2) p += 2;
  if (p >= len - 8) return NULL;
  return (uint8_t *)stbi_zlib_decode_noheader_malloc((const char *)g + p,
                                                     (int)(len - 8 - p), out_len);
}

void Dkc1Dk64Free(void) {
  for (int i = 0; i < kDk64TexCount; i++) {
    free(s_pixels[i]);
    s_pixels[i] = NULL;
  }
  memset(s_tex, 0, sizeof s_tex);
  memset(s_glyphs, 0, sizeof s_glyphs);
  s_ready = false;
}

bool Dkc1Dk64Load(const char *path, char *error, size_t error_size) {
  Dkc1Dk64Free();
  if (!path || !*path) {
    SetError(error, error_size, "no DK64 ROM path");
    return false;
  }
  size_t size = 0;
  uint8_t *rom = ReadFile(path, &size);
  if (!rom) {
    SetError(error, error_size, "cannot read the DK64 ROM");
    return false;
  }
  if (size >= 4 && Le32(rom) == 0x04034b50u) {
    size_t inner = 0;
    uint8_t *unzipped = UnzipRom(rom, size, &inner);
    free(rom);
    rom = unzipped;
    size = inner;
    if (!rom) {
      SetError(error, error_size, "no 32 MB N64 ROM inside the zip");
      return false;
    }
  }
  uint8_t hash[32];
  if (size != kRomSize || !NormalizeByteOrder(rom, size) ||
      (sha256_compute(rom, size, hash), memcmp(hash, kRomSha256, 32) != 0)) {
    free(rom);
    SetError(error, error_size,
             "not the Donkey Kong 64 (USA) retail ROM; menus stay plain");
    return false;
  }
  bool ok = true;
  for (int i = 0; i < kDk64TexCount && ok; i++) {
    const TextureSpec *t = &kSpecs[i];
    int len = 0;
    uint8_t *texels = Entry(rom, t->table, t->index, &len);
    const int count = t->w * t->h;
    uint32_t *px = texels && len >= count * 2 ? malloc((size_t)count * 4) : NULL;
    if (px) {
      for (int k = 0; k < count; k++) {
        const uint32_t v = (uint32_t)texels[k * 2] << 8 | texels[k * 2 + 1];
        const uint32_t r = ((v >> 11) & 31) * 255 / 31;
        const uint32_t g = ((v >> 6) & 31) * 255 / 31;
        const uint32_t b = ((v >> 1) & 31) * 255 / 31;
        px[k] = (v & 1 ? 0xff000000u : 0) | r << 16 | g << 8 | b;
      }
      s_pixels[i] = px;
      s_tex[i] = (Dkc1Dk64Texture){t->w, t->h, px};
    } else {
      ok = false;
    }
    free(texels);
  }
  free(rom);
  if (!ok) {
    Dkc1Dk64Free();
    SetError(error, error_size, "a DK64 menu texture did not decode");
    return false;
  }
  /* Cut the font strips at their transparent columns. */
  size_t order = 0;
  for (int s = kDk64TexFontFirst; s <= kDk64TexFontLast; s++) {
    const Dkc1Dk64Texture *t = &s_tex[s];
    for (int x = 0; x < t->w;) {
      bool ink = false;
      for (int y = 0; y < t->h && !ink; y++) ink = (t->px[y * t->w + x] >> 24) != 0;
      if (!ink) { x++; continue; }
      const int start = x;
      for (; x < t->w; x++) {
        bool any = false;
        for (int y = 0; y < t->h && !any; y++) any = (t->px[y * t->w + x] >> 24) != 0;
        if (!any) break;
      }
      if (order < sizeof kFontOrder) {
        const unsigned char ch = (unsigned char)kFontOrder[order];
        if (ch) s_glyphs[ch] = (Dkc1Dk64Glyph){t, start, x - start};
      }
      order++;
    }
  }
  if (order != sizeof kFontOrder) {
    Dkc1Dk64Free();
    SetError(error, error_size, "the DK64 menu font did not split as expected");
    return false;
  }
  s_ready = true;
  return true;
}

const Dkc1Dk64Glyph *Dkc1Dk64FontGlyph(char c) {
  if (!s_ready) return NULL;
  const unsigned char u = (unsigned char)toupper((unsigned char)c);
  return u < 128 && s_glyphs[u].strip ? &s_glyphs[u] : NULL;
}

bool Dkc1Dk64Ready(void) { return s_ready; }

const Dkc1Dk64Texture *Dkc1Dk64Get(int id) {
  if (!s_ready || id < 0 || id >= kDk64TexCount) return NULL;
  return &s_tex[id];
}

static bool NameMatches(const char *name) {
  char lower[512];
  const size_t len = strlen(name);
  if (len < 5 || len >= sizeof lower) return false;
  for (size_t k = 0; k <= len; k++) lower[k] = (char)tolower((unsigned char)name[k]);
  if (strcmp(lower + len - 4, ".zip") != 0 && !HasRomExtension(lower, len))
    return false;
  return strstr(lower, "donkey kong 64") || strstr(lower, "dk64");
}

bool Dkc1Dk64Find(const char *const *dirs, int dir_count, char *out,
                  size_t out_size) {
  for (int d = 0; d < dir_count; d++) {
    if (!dirs[d] || !*dirs[d]) continue;
#if defined(_WIN32)
    char pattern[1024];
    snprintf(pattern, sizeof pattern, "%s\\*", dirs[d]);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pattern, &fd);
    if (h == -1) continue;
    bool found = false;
    do {
      if (!(fd.attrib & _A_SUBDIR) && NameMatches(fd.name)) {
        snprintf(out, out_size, "%s\\%s", dirs[d], fd.name);
        found = true;
      }
    } while (!found && _findnext(h, &fd) == 0);
    _findclose(h);
    if (found) return true;
#else
    DIR *dir = opendir(dirs[d]);
    if (!dir) continue;
    struct dirent *e;
    bool found = false;
    while (!found && (e = readdir(dir))) {
      if (e->d_name[0] != '.' && NameMatches(e->d_name)) {
        snprintf(out, out_size, "%s/%s", dirs[d], e->d_name);
        found = true;
      }
    }
    closedir(dir);
    if (found) return true;
#endif
  }
  return false;
}
