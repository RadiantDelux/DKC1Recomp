/* SNES-style touch controls: layout, finger tracking and quads (see the
 * header). No SDL and no pictures here, so tests can drive it directly. */
#include "dkc1_touch.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "dkc1_touch_art_layout.h"
#include "ios/ios_touch_button.h"

enum { kMaxFingers = 10 };
/* What a finger is on. Face buttons use their kTouchFace* index. */
enum { kOnNothing = -1, kOnFace = 0, kOnDpad = kTouchFaceCount, kOnL, kOnR,
       kOnSelect, kOnStart, kOnMenu };

typedef struct Rect { float x0, y0, x1, y1; } Rect;
typedef struct Finger {
  bool used, rolled;
  bool lifting;        /* lifted too soon: released at release_at */
  int64_t id;
  int on;
  float x0, y0;
  double down_at, up_at, release_at;
} Finger;

/* A press always lasts this long, so a tap shorter than a frame still
 * reaches the game and the menu. */
static const double kMinPressSeconds = 0.05;

static const uint32_t kFaceMask[kTouchFaceCount] = {0x001, 0x002, 0x100, 0x200}; /* B Y A X */
static const uint32_t kSmallMask[] = {0x400, 0x800, 0x004, 0x008, 0}; /* L R Sel Start Menu */

static int s_mode = kDkc1TouchAuto, s_opacity = 80;
static bool s_shown;               /* Auto: the screen was touched */
static int s_width, s_height;
static float s_base;               /* layout unit: the short side, capped */
static int s_inset[4];             /* left, top, right, bottom: kept clear */
static Rect s_rect[kDkc1TouchImageCount];
static Finger s_fingers[kMaxFingers];
static Dkc1IOSTouchButton s_face[kTouchFaceCount];
static int s_small[5];             /* fingers on L, R, Select, Start, Menu */
static uint32_t s_dpad;
static bool s_menu_tap;

static float ImageAspect(int image) {
  return (float)kTouchArtSize[image][0] / (float)kTouchArtSize[image][1];
}

static Rect Place(int image, float height, float cx, float cy) {
  const float w = height * ImageAspect(image);
  return (Rect){cx - w / 2, cy - height / 2, cx + w / 2, cy + height / 2};
}

void Dkc1TouchSetInsets(int left, int top, int right, int bottom) {
  const int next[4] = {left > 0 ? left : 0, top > 0 ? top : 0,
                       right > 0 ? right : 0, bottom > 0 ? bottom : 0};
  if (!memcmp(next, s_inset, sizeof next)) return;
  memcpy(s_inset, next, sizeof next);
  s_width = s_height = 0; /* lay out again on the next call */
}

void Dkc1TouchSetLayout(int full_width, int full_height) {
  if (full_width == s_width && full_height == s_height) return;
  s_width = full_width;
  s_height = full_height;
  /* The controls stay inside the safe area (rounded corners, camera
   * housing, home indicator); without insets that is the whole surface. */
  const float ox = (float)s_inset[0], oy = (float)s_inset[1];
  float width = (float)(full_width - s_inset[0] - s_inset[2]);
  float height = (float)(full_height - s_inset[1] - s_inset[3]);
  if (width < full_width * 0.5f || height < full_height * 0.5f) {
    width = (float)full_width; /* nonsense insets: ignore them */
    height = (float)full_height;
  }
  const float x0 = width == full_width ? 0 : ox, y0 = height == full_height ? 0 : oy;
  /* Landscape: sized by the height; portrait: by the width. */
  const float base = fminf(height, width * 0.62f);
  const float m = base * 0.05f;
  s_base = base;
  const float dh = base * 0.42f, ch = base * 0.48f;
  const float dw = dh * ImageAspect(kDkc1TouchImageDpad);
  const float cw = ch * ImageAspect(kDkc1TouchImageButtons);
  const float right = x0 + width, bottom = y0 + height, mid = x0 + width / 2.0f;
  s_rect[kDkc1TouchImageDpad] = Place(kDkc1TouchImageDpad, dh, x0 + m + dw / 2, bottom - m - dh / 2);
  s_rect[kDkc1TouchImageButtons] =
      Place(kDkc1TouchImageButtons, ch, right - m - cw / 2, bottom - m - ch / 2);
  const float lh = base * 0.09f, lw = lh * ImageAspect(kDkc1TouchImageL);
  s_rect[kDkc1TouchImageL] = Place(kDkc1TouchImageL, lh, x0 + m + lw / 2, y0 + m * 0.6f + lh / 2);
  s_rect[kDkc1TouchImageR] = Place(kDkc1TouchImageR, lh, right - m - lw / 2, y0 + m * 0.6f + lh / 2);
  const float sh = base * 0.12f, sy = bottom - m * 0.5f - sh / 2;
  s_rect[kDkc1TouchImageSelect] = Place(kDkc1TouchImageSelect, sh, mid - base * 0.10f, sy);
  s_rect[kDkc1TouchImageStart] = Place(kDkc1TouchImageStart, sh, mid + base * 0.10f, sy);
  s_rect[kDkc1TouchImageMenu] = Place(kDkc1TouchImageMenu, sh, mid, y0 + m * 0.5f + sh / 2);
}

void Dkc1TouchSetMode(int mode) {
  s_mode = mode < kDkc1TouchAuto || mode > kDkc1TouchOff ? kDkc1TouchAuto : mode;
  if (s_mode == kDkc1TouchOff) Dkc1TouchCancel();
}

void Dkc1TouchSetOpacity(int percent) {
  s_opacity = percent < 20 ? 20 : percent > 100 ? 100 : percent;
}

void Dkc1TouchShow(void) { s_shown = true; }

bool Dkc1TouchVisible(void) {
  return s_mode == kDkc1TouchOn || (s_mode == kDkc1TouchAuto && s_shown);
}

static void FaceCentre(int face, float *cx, float *cy, float *r) {
  const Rect b = s_rect[kDkc1TouchImageButtons];
  const float w = b.x1 - b.x0, h = b.y1 - b.y0;
  *cx = b.x0 + kTouchArtFace[face][0] * w;
  *cy = b.y0 + kTouchArtFace[face][1] * h;
  *r = kTouchArtFace[face][2] * w;
}

static bool InRect(Rect r, float x, float y, float grow) {
  const float gx = (r.x1 - r.x0) * grow, gy = (r.y1 - r.y0) * grow;
  return x >= r.x0 - gx && x <= r.x1 + gx && y >= r.y0 - gy && y <= r.y1 + gy;
}

/* The control under a new finger: the nearest face button within reach
 * (anywhere on the grey well), the cross (a generous circle), or one of the
 * small buttons. */
static int HitTest(float x, float y) {
  const Rect b = s_rect[kDkc1TouchImageButtons];
  const float bcx = (b.x0 + b.x1) / 2, bcy = (b.y0 + b.y1) / 2;
  const float well = (b.x1 - b.x0) * 0.55f;
  int best = kOnNothing;
  float best_d = 0;
  for (int f = 0; f < kTouchFaceCount; f++) {
    float cx, cy, r;
    FaceCentre(f, &cx, &cy, &r);
    const float d = hypotf(x - cx, y - cy);
    if ((d <= r * 1.35f || hypotf(x - bcx, y - bcy) <= well) &&
        (best == kOnNothing || d < best_d)) {
      best = kOnFace + f;
      best_d = d;
    }
  }
  if (best != kOnNothing) return best;
  const Rect d = s_rect[kDkc1TouchImageDpad];
  const float dcx = (d.x0 + d.x1) / 2, dcy = (d.y0 + d.y1) / 2;
  if (hypotf(x - dcx, y - dcy) <= fmaxf(d.x1 - d.x0, d.y1 - d.y0) * 0.65f) return kOnDpad;
  static const int smalls[] = {kDkc1TouchImageL, kDkc1TouchImageR, kDkc1TouchImageSelect,
                               kDkc1TouchImageStart, kDkc1TouchImageMenu};
  for (int i = 0; i < 5; i++)
    if (InRect(s_rect[smalls[i]], x, y, 0.25f)) return kOnL + i;
  return kOnNothing;
}

/* Up/down/left/right from the offset to the cross's centre, with diagonals;
 * a finger may slide beyond the picture and keep its direction. */
static uint32_t DpadMask(float x, float y) {
  const Rect d = s_rect[kDkc1TouchImageDpad];
  const float nx = (x - (d.x0 + d.x1) / 2) / ((d.x1 - d.x0) / 2);
  const float ny = (y - (d.y0 + d.y1) / 2) / ((d.y1 - d.y0) / 2);
  const float dead = 0.28f;
  return (nx < -dead ? 0x40u : nx > dead ? 0x80u : 0) |
         (ny < -dead ? 0x10u : ny > dead ? 0x20u : 0);
}

static Finger *FindFinger(int64_t id) {
  for (int i = 0; i < kMaxFingers; i++)
    if (s_fingers[i].used && s_fingers[i].id == id) return &s_fingers[i];
  return NULL;
}

/* A thumb that started on Y presses B too while it covers B. */
static void UpdateRoll(Finger *f, float x, float y) {
  if (f->on != kOnFace + kTouchFaceY) return;
  float cx, cy, r;
  FaceCentre(kTouchFaceB, &cx, &cy, &r);
  const bool hit = Dkc1IOSTouchRollHits(x - cx, y - cy, 2 * r, 2 * r,
                                        s_base * 0.05f, f->rolled);
  if (hit && !f->rolled) {
    Dkc1IOSTouchRollBegin(&s_face[kTouchFaceB]);
    s_face[kTouchFaceY].tap_candidate = false;
  } else if (!hit && f->rolled) {
    Dkc1IOSTouchRollEnd(&s_face[kTouchFaceB]);
  }
  f->rolled = hit;
}

void Dkc1TouchFingerDown(int64_t id, float x, float y, double time) {
  if (s_mode == kDkc1TouchOff || !s_width) return;
  if (s_mode == kDkc1TouchAuto && !s_shown) s_shown = true;
  if (FindFinger(id)) return;
  Finger *f = NULL;
  for (int i = 0; i < kMaxFingers && !f; i++)
    if (!s_fingers[i].used) f = &s_fingers[i];
  if (!f) return;
  const int on = HitTest(x, y);
  if (on == kOnNothing) return;
  *f = (Finger){.used = true, .id = id, .on = on, .x0 = x, .y0 = y, .down_at = time};
  if (on < kOnDpad) {
    Dkc1IOSTouchBegin(&s_face[on], time);
    UpdateRoll(f, x, y);
  } else if (on == kOnDpad) {
    s_dpad = DpadMask(x, y);
  } else {
    s_small[on - kOnL]++;
  }
}

void Dkc1TouchFingerMove(int64_t id, float x, float y, double time) {
  (void)time;
  Finger *f = FindFinger(id);
  if (!f || f->lifting) return;
  if (f->on < kOnDpad) {
    if (hypotf(x - f->x0, y - f->y0) > s_base * 0.08f) s_face[f->on].tap_candidate = false;
    UpdateRoll(f, x, y);
  } else if (f->on == kOnDpad) {
    s_dpad = DpadMask(x, y);
  }
}

static void Release(Finger *f, double time, bool cancelled) {
  if (f->on < kOnDpad) {
    if (f->rolled) Dkc1IOSTouchRollEnd(&s_face[kTouchFaceB]);
    if (!cancelled) Dkc1IOSTouchEnd(&s_face[f->on], time, f->on == kOnFace + kTouchFaceY);
  } else if (f->on == kOnDpad) {
    s_dpad = 0;
  } else {
    if (s_small[f->on - kOnL] > 0) s_small[f->on - kOnL]--;
    if (f->on == kOnMenu && !cancelled) s_menu_tap = true;
  }
  f->used = false;
  f->lifting = false;
}

void Dkc1TouchFingerUp(int64_t id, float x, float y, double time) {
  Finger *f = FindFinger(id);
  if (!f || f->lifting) return;
  Dkc1TouchFingerMove(id, x, y, time);
  if (time - f->down_at < kMinPressSeconds) {
    f->lifting = true; /* Dkc1TouchUpdate releases it */
    f->up_at = time;
    f->release_at = f->down_at + kMinPressSeconds;
    f->id = INT64_MIN + (f - s_fingers); /* the id may be reused at once */
    return;
  }
  Release(f, time, false);
}

void Dkc1TouchUpdate(double now) {
  for (int i = 0; i < kMaxFingers; i++)
    if (s_fingers[i].used && s_fingers[i].lifting && now >= s_fingers[i].release_at)
      Release(&s_fingers[i], s_fingers[i].up_at, false);
}

void Dkc1TouchCancel(void) {
  for (int i = 0; i < kMaxFingers; i++)
    if (s_fingers[i].used) Release(&s_fingers[i], 0, true);
  for (int i = 0; i < kTouchFaceCount; i++) Dkc1IOSTouchCancel(&s_face[i]);
  memset(s_small, 0, sizeof s_small);
  s_dpad = 0;
}

void Dkc1TouchOtherInput(void) {
  if (s_mode != kDkc1TouchAuto || !s_shown) return;
  s_shown = false;
  Dkc1TouchCancel();
}

uint32_t Dkc1TouchButtons(void) {
  if (!Dkc1TouchVisible()) return 0;
  uint32_t mask = s_dpad;
  for (int i = 0; i < kTouchFaceCount; i++)
    if (Dkc1IOSTouchPressed(&s_face[i])) mask |= kFaceMask[i];
  for (int i = 0; i < 5; i++)
    if (s_small[i]) mask |= kSmallMask[i];
  return mask;
}

bool Dkc1TouchTakeMenu(void) {
  const bool tap = s_menu_tap;
  s_menu_tap = false;
  return tap;
}

bool Dkc1TouchYLatched(void) { return s_face[kTouchFaceY].latched; }

static void Add(Dkc1TouchQuad *out, int *n, int max, int image,
                float u0, float v0, float u1, float v1, float shade) {
  if (*n >= max) return;
  const float a = s_opacity / 100.0f;
  const Rect full = s_rect[image];
  const float w = full.x1 - full.x0, h = full.y1 - full.y0;
  out[(*n)++] = (Dkc1TouchQuad){image, full.x0 + u0 * w, full.y0 + v0 * h,
                                full.x0 + u1 * w, full.y0 + v1 * h, u0, v0, u1, v1,
                                shade, shade, shade, a};
}

int Dkc1TouchQuads(Dkc1TouchQuad *out, int max) {
  if (!Dkc1TouchVisible() || !s_width) return 0;
  int n = 0;
  const float pressed = 0.55f;
  const uint32_t mask = Dkc1TouchButtons();
  static const int smalls[] = {kDkc1TouchImageL, kDkc1TouchImageR, kDkc1TouchImageSelect,
                               kDkc1TouchImageStart, kDkc1TouchImageMenu};
  for (int i = 0; i < 5; i++)
    Add(out, &n, max, smalls[i], 0, 0, 1, 1, s_small[i] ? pressed : 1);
  Add(out, &n, max, kDkc1TouchImageDpad, 0, 0, 1, 1, 1);
  /* Pressed arms of the cross, drawn again darker. */
  static const float arms[4][4] = {{0.32f, 0.0f, 0.68f, 0.40f}, {0.32f, 0.60f, 0.68f, 1.0f},
                                   {0.0f, 0.32f, 0.40f, 0.68f}, {0.60f, 0.32f, 1.0f, 0.68f}};
  for (int i = 0; i < 4; i++)
    if (mask & (0x10u << i))
      Add(out, &n, max, kDkc1TouchImageDpad, arms[i][0], arms[i][1], arms[i][2],
          arms[i][3], pressed);
  Add(out, &n, max, kDkc1TouchImageButtons, 0, 0, 1, 1, 1);
  /* A pressed face button gets a dark disc over it; a held Y a green one,
   * as on iOS (darker while a finger is on it too). */
  for (int f = 0; f < kTouchFaceCount; f++) {
    const bool down = (mask & kFaceMask[f]) != 0;
    const bool held = f == kTouchFaceY && s_face[f].latched;
    if ((!down && !held) || n >= max) continue;
    float cx, cy, r;
    FaceCentre(f, &cx, &cy, &r);
    r *= 1.02f;
    const float a = s_opacity / 100.0f;
    out[n++] = held ? (Dkc1TouchQuad){kDkc1TouchImageDisc, cx - r, cy - r, cx + r, cy + r,
                                      0, 0, 1, 1, down ? 0.2f : 0.35f, down ? 0.75f : 1.0f,
                                      down ? 0.2f : 0.35f, 0.45f * a}
                    : (Dkc1TouchQuad){kDkc1TouchImageDisc, cx - r, cy - r, cx + r, cy + r,
                                      0, 0, 1, 1, 0, 0, 0, 0.45f * a};
  }
  return n;
}
