/* Free menu art (see the header), decoded on first use. */
#include "dkc1_menu_art.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "stb_image.h"
#include "dkc1_menu_art_data.h"

_Static_assert(kMenuArtFontHeight == kDk64FontHeight,
               "the free font must match DK64's strip height");

static bool s_tried, s_ok;
static Dkc1Dk64Texture s_font;
static Dkc1Dk64Glyph s_glyphs[128];
static Dkc1Dk64Texture s_tex[kDk64TexCount];
static uint32_t *s_pixels[kDk64TexCount + 1];

/* PNG -> 0xAARRGGBB, straight alpha, as the DK64 loader gives. */
static bool Decode(const unsigned char *png, size_t size, Dkc1Dk64Texture *t,
                   uint32_t **store) {
  int w = 0, h = 0, n = 0;
  unsigned char *rgba = stbi_load_from_memory(png, (int)size, &w, &h, &n, 4);
  if (!rgba) return false;
  uint32_t *px = malloc((size_t)w * h * sizeof *px);
  if (!px) { stbi_image_free(rgba); return false; }
  for (int i = 0; i < w * h; i++) {
    const unsigned char *p = rgba + (size_t)i * 4;
    px[i] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
  }
  stbi_image_free(rgba);
  t->w = w;
  t->h = h;
  t->px = px;
  *store = px;
  return true;
}

static int TextureId(const char *name) {
  if (!strcmp(name, "Wood")) return kDk64TexWood;
  if (!strcmp(name, "Plank")) return kDk64TexPlank;
  if (!strcmp(name, "Arrow")) return kDk64TexArrowFirst;
  return -1;
}

static void Load(void) {
  if (s_tried) return;
  s_tried = true;
  const char *env = getenv("DKC1_MENU_ART");
  if (env && env[0] == '0') return;
  if (!Decode(kMenuArtFontPng, sizeof kMenuArtFontPng, &s_font,
              &s_pixels[kDk64TexCount]))
    return;
  for (size_t i = 0; i < sizeof kMenuArtGlyphs / sizeof kMenuArtGlyphs[0]; i++) {
    const unsigned char c = (unsigned char)kMenuArtGlyphs[i].c;
    s_glyphs[c].strip = &s_font;
    s_glyphs[c].x = kMenuArtGlyphs[i].x;
    s_glyphs[c].w = kMenuArtGlyphs[i].w;
  }
#define MENU_ART_TEXTURE(name)                                              \
  {                                                                         \
    const int id = TextureId(#name);                                        \
    if (id >= 0)                                                            \
      Decode(kMenuArt##name##Png, sizeof kMenuArt##name##Png, &s_tex[id],   \
             &s_pixels[id]);                                                \
  }
  MENU_ART_TEXTURES
#undef MENU_ART_TEXTURE
  s_ok = true;
}

const Dkc1Dk64Texture *Dkc1MenuArtGet(int id) {
  Load();
  if (!s_ok || id < 0 || id >= kDk64TexCount) return NULL;
  /* One arrow frame stands for DK64's eleven. */
  if (id > kDk64TexArrowFirst && id <= kDk64TexArrowLast) id = kDk64TexArrowFirst;
  return s_tex[id].px ? &s_tex[id] : NULL;
}

const Dkc1Dk64Glyph *Dkc1MenuArtGlyph(char c) {
  Load();
  if (!s_ok) return NULL;
  const unsigned char u = (unsigned char)toupper((unsigned char)c);
  return u < 128 && s_glyphs[u].strip ? &s_glyphs[u] : NULL;
}

void Dkc1MenuArtFree(void) {
  for (int i = 0; i <= kDk64TexCount; i++) {
    free(s_pixels[i]);
    s_pixels[i] = NULL;
  }
  memset(s_tex, 0, sizeof s_tex);
  memset(s_glyphs, 0, sizeof s_glyphs);
  memset(&s_font, 0, sizeof s_font);
  s_ok = false;
  s_tried = false;
}
