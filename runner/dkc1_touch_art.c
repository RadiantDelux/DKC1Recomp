/* The touch controls' pictures (dkc1_touch_art_data.h), decoded on first
 * use. stb_image is compiled here privately (static, PNG only), so this
 * file works with or without the Lua mods build. */
#include "dkc1_touch.h"

#include <math.h>
#include <stdlib.h>

/* stb declares functions it leaves out with STBI_ONLY_PNG; GCC reports
 * those at the end of the file, so the warning stays off for all of it. */
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../third_party/stb/stb_image.h"

#include "dkc1_touch_art_data.h"

_Static_assert((int)kTouchArtCount == (int)kDkc1TouchImageDisc, "touch pictures out of step");

static Dkc1TouchImage s_images[kDkc1TouchImageCount];
static bool s_tried[kDkc1TouchImageCount];

const Dkc1TouchImage *Dkc1TouchImageGet(int image) {
  if (image < 0 || image >= kDkc1TouchImageCount) return NULL;
  if (!s_tried[image] && image == kDkc1TouchImageDisc) {
    s_tried[image] = true;
    enum { kSize = 128 };
    uint32_t *px = malloc(kSize * kSize * sizeof *px);
    if (px) {
      /* White, with an antialiased edge one pixel wide. */
      for (int y = 0; y < kSize; y++)
        for (int x = 0; x < kSize; x++) {
          const float dx = x + 0.5f - kSize / 2.0f, dy = y + 0.5f - kSize / 2.0f;
          float a = kSize / 2.0f - 1 - sqrtf(dx * dx + dy * dy) + 0.5f;
          a = a < 0 ? 0 : a > 1 ? 1 : a;
          px[y * kSize + x] = (uint32_t)(a * 255 + 0.5f) << 24 | 0xFFFFFF;
        }
      s_images[image] = (Dkc1TouchImage){px, kSize, kSize};
    }
  }
  if (!s_tried[image]) {
    s_tried[image] = true;
    int w = 0, h = 0, n = 0;
    unsigned char *rgba = stbi_load_from_memory(kTouchArt[image].png, (int)kTouchArt[image].size,
                                                &w, &h, &n, 4);
    uint32_t *px = rgba ? malloc((size_t)w * h * sizeof *px) : NULL;
    if (px) {
      for (int i = 0; i < w * h; i++) {
        const unsigned char *p = rgba + (size_t)i * 4;
        px[i] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
      }
      s_images[image] = (Dkc1TouchImage){px, w, h};
    }
    stbi_image_free(rgba);
  }
  return s_images[image].px ? &s_images[image] : NULL;
}
