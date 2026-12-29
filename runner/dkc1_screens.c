#include "dkc1_screens.h"

#include <stdlib.h>
#include <string.h>

#include "common_rtl.h"
#include "dkc1_game_hooks.h"
#include "dkc1_ghost.h"
#include "dkc1_video.h"
#include "snes/ppu.h"

/* Payload, little-endian:
 *   0 version    1 flags (1 somebody watches here, 2 in a level)
 *   2 epoch: goes up when the place changes; older blocks are void
 *   3 brightness 0-15    4 view x    6 view y (world pixels, down)
 *   8 lives      9 actors    10 bananas    11 which actor leads (255: none)
 *   12 sequence
 *   actors, 8 bytes: pose/4 | flip << 12, palette, x, y (from the view's corner)
 *   bananas, 2 bytes: x, y
 *   blocks: 3 bytes (x/32 | y/32 << 11 | fine << 22), then 32 bytes (8x8
 *   texels) or, fine, 128 (16x16), in 4x4 cells of two RGB565 colours and
 *   sixteen 2-bit steps between them.
 * A block is 32x32 world pixels. */
enum {
  kVersion = 1,
  kFixed = 13,
  kActorBytes = 8,
  kMaxActors = 16,
  kMaxBananas = 14,
  kBlock = 32,
  kAcross = 32, kDown = 16, /* blocks kept: 1024 x 512 pixels around the view */
  kCoarseBytes = 3 + 32,
  kFineBytes = 3 + 128,
  kMaxPayload = 500, /* one packet stays within the protocol's 512 bytes */
  kSettleFrames = 12,
  kWatchFrames = 600,
  kRefreshFrames = 300,
};

typedef struct SentBlock {
  uint16_t bx, by;
  uint8_t kind;    /* 0 never sent, 1 coarse, 2 fine */
  uint8_t covered; /* share of it that was visible, 0-64 */
  uint8_t mean[3];
  uint16_t inside; /* and how much was in the picture at all, 0-1024 */
  uint32_t when;
} SentBlock;

typedef struct KeptBlock {
  uint16_t bx, by;
  uint8_t kind;
  uint32_t px[16 * 16];
} KeptBlock;

typedef struct Actor {
  uint16_t pose, palette;
  int16_t x, y;
  bool flip;
} Actor;

typedef struct Screen {
  bool known, fresh;
  uint8_t epoch, flags, brightness, lives, actors, bananas, lead, sequence;
  uint16_t view_x, view_y;
  uint32_t when;
  Actor actor[kMaxActors];
  uint8_t banana[kMaxBananas][2];
  KeptBlock blocks[kAcross * kDown];
  uint32_t picture[kDkc1ScreenWidth * kDkc1ScreenHeight];
} Screen;

static bool s_viewing;
static uint32_t s_frame;        /* counts drawn frames */
static uint32_t s_watched_at;   /* last sign that somebody watches */
static bool s_watched;
static uint8_t s_sprites[224][256 + 2 * 1024]; /* 1: a sprite covers the pixel */
static SentBlock s_sent[kAcross * kDown];
static uint8_t s_epoch, s_sequence;
static uint32_t s_place = 0xffffffffu, s_settled, s_arrived;
static uint32_t s_present_mask;
static Screen *s_screens[kDkc1NetMaxPlayers];

static void Put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static unsigned Get16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned Ram16(uint32_t a) { return g_ram[a] | (unsigned)g_ram[a + 1] << 8; }

/* Called for each line drawn, while its sprites are still in the buffer. */
static void LineDrawn(int line) {
  if (line < 1 || line > 224) return;
  const int extra = Dkc1VideoExtra(), width = Dkc1VideoWidth();
  uint8_t *row = s_sprites[line - 1];
  if (width > (int)sizeof s_sprites[0]) return;
  if (!g_ppu->lineHasSprites) { memset(row, 0, (size_t)width); return; }
  const PpuZbufType *src = g_ppu->objBuffer.data + kPpuExtraLeftRight - extra;
  for (int x = 0; x < width; x++) row[x] = (src[x] & 0xf) != 0;
}

void Dkc1ScreensSetViewing(bool viewing) {
  s_viewing = viewing;
}
bool Dkc1ScreensViewing(void) { return s_viewing; }

/* Blocks ------------------------------------------------------------------ */

typedef struct Source {
  const uint32_t *px;
  size_t pitch; /* in pixels */
  int width, column; /* column: where the view's left edge is in the picture */
  uint16_t view_x, view_y;
  bool mask;
} Source;

/* The visible part of a block at `size` texels a side. Returns how many of 64
 * sample cells were visible; texels nobody saw take their neighbour's. */
static int ReadBlock(const Source *s, unsigned bx, unsigned by, int size,
                     uint32_t out[256], uint8_t mean[3]) {
  const int step = kBlock / size;
  const int x0 = (int16_t)(uint16_t)(bx * kBlock - s->view_x) + s->column;
  const int y0 = (int16_t)(uint16_t)(by * kBlock - s->view_y);
  bool have[256];
  int seen = 0;
  unsigned long all[3] = {0};
  for (int ty = 0; ty < size; ty++)
    for (int tx = 0; tx < size; tx++) {
      unsigned r = 0, g = 0, b = 0, n = 0;
      for (int y = 0; y < step; y++) {
        const int py = y0 + ty * step + y;
        if (py < 0 || py >= 224) continue;
        for (int x = 0; x < step; x++) {
          const int px = x0 + tx * step + x;
          if (px < 0 || px >= s->width || (s->mask && s_sprites[py][px])) continue;
          const uint32_t c = s->px[(size_t)py * s->pitch + (size_t)px];
          r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255;
          n++;
        }
      }
      const int i = ty * size + tx;
      have[i] = n > 0;
      if (!n) { out[i] = 0; continue; }
      seen++;
      out[i] = (r / n) << 16 | (g / n) << 8 | (b / n);
      all[0] += r / n; all[1] += g / n; all[2] += b / n;
    }
  if (!seen) return 0;
  for (int c = 0; c < 3; c++) mean[c] = (uint8_t)(all[c] / (unsigned)seen);
  if (seen < size * size) { /* grow the known texels into the holes */
    for (int left = size * size - seen, pass = 0; left > 0 && pass < size * 2; pass++) {
      bool next[256];
      memcpy(next, have, sizeof next);
      for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
          const int i = y * size + x;
          if (have[i]) continue;
          int from = -1;
          if (x > 0 && have[i - 1]) from = i - 1;
          else if (x < size - 1 && have[i + 1]) from = i + 1;
          else if (y > 0 && have[i - size]) from = i - size;
          else if (y < size - 1 && have[i + size]) from = i + size;
          if (from < 0) continue;
          out[i] = out[from];
          next[i] = true;
          left--;
        }
      memcpy(have, next, sizeof have);
    }
  }
  return seen * 64 / (size * size);
}

static uint16_t To565(uint32_t c) {
  return (uint16_t)(((c >> 19) & 31) << 11 | ((c >> 10) & 63) << 5 | ((c >> 3) & 31));
}
static uint32_t From565(unsigned c) {
  const unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
  return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}
static void Steps(unsigned a, unsigned b, uint32_t out[4]) {
  out[0] = From565(a);
  out[3] = From565(b);
  for (int i = 1; i < 3; i++) {
    uint32_t c = 0;
    for (int sh = 0; sh <= 16; sh += 8)
      c |= ((((out[0] >> sh) & 255) * (3u - (unsigned)i) +
             ((out[3] >> sh) & 255) * (unsigned)i + 1) / 3) << sh;
    out[i] = c;
  }
}
static int Apart(uint32_t a, uint32_t b) {
  int d = 0;
  for (int sh = 0; sh <= 16; sh += 8) {
    const int v = (int)((a >> sh) & 255) - (int)((b >> sh) & 255);
    d += v * v * (sh == 8 ? 2 : 1);
  }
  return d;
}

static uint8_t *PackCells(uint8_t *p, const uint32_t *px, int size) {
  for (int cy = 0; cy < size; cy += 4)
    for (int cx = 0; cx < size; cx += 4) {
      uint32_t cell[16];
      for (int i = 0; i < 16; i++) cell[i] = px[(cy + i / 4) * size + cx + i % 4];
      /* The two colours furthest apart, starting from the first texel. */
      int a = 0, b = 0, best = -1;
      for (int i = 0; i < 16; i++) if (Apart(cell[0], cell[i]) > best) { best = Apart(cell[0], cell[i]); a = i; }
      best = -1;
      for (int i = 0; i < 16; i++) if (Apart(cell[a], cell[i]) > best) { best = Apart(cell[a], cell[i]); b = i; }
      const unsigned ca = To565(cell[a]), cb = To565(cell[b]);
      uint32_t step[4], bits = 0;
      Steps(ca, cb, step);
      for (int i = 0; i < 16; i++) {
        int pick = 0;
        for (int k = 1; k < 4; k++)
          if (Apart(step[k], cell[i]) < Apart(step[pick], cell[i])) pick = k;
        bits |= (uint32_t)pick << (2 * i);
      }
      Put16(p, ca); Put16(p + 2, cb); Put16(p + 4, bits & 0xffff); Put16(p + 6, bits >> 16);
      p += 8;
    }
  return p;
}

static const uint8_t *UnpackCells(const uint8_t *p, uint32_t *px, int size) {
  for (int cy = 0; cy < size; cy += 4)
    for (int cx = 0; cx < size; cx += 4, p += 8) {
      uint32_t step[4];
      Steps(Get16(p), Get16(p + 2), step);
      const uint32_t bits = Get16(p + 4) | (uint32_t)Get16(p + 6) << 16;
      for (int i = 0; i < 16; i++)
        px[(cy + i / 4) * size + cx + i % 4] = step[(bits >> (2 * i)) & 3];
    }
  return p;
}

/* Sending ----------------------------------------------------------------- */

static size_t PutScene(uint8_t *p, const Source *src, const Dkc1NetPlayerState *local) {
  const bool level = local->in_level;
  p[0] = kVersion;
  p[1] = (uint8_t)((s_viewing ? 1 : 0) | (level ? 2 : 0));
  p[2] = s_epoch;
  p[3] = PPU_forcedBlank(g_ppu) ? 0 : (uint8_t)PPU_brightness(g_ppu);
  Put16(p + 4, src->view_x);
  Put16(p + 6, src->view_y);
  p[8] = (uint8_t)Ram16(0x0575);
  p[9] = p[10] = 0;
  p[11] = 255;
  p[12] = ++s_sequence;
  size_t n = kFixed;
  if (!level) return n; /* fixed screens are sent whole, sprites and all */
  for (uint32_t slot = 0x02; slot <= 0x32 && p[9] < kMaxActors; slot += 2) {
    const uint16_t pose = (uint16_t)Ram16(0x0d11 + slot);
    const uint16_t look = (uint16_t)Ram16(0x0c69 + slot);
    if (!Ram16(0x0d45 + slot) || !pose || (pose & 3) || pose >= 0x4000) continue;
    const int x = (int16_t)(uint16_t)(Ram16(0x0b19 + slot) - src->view_x);
    /* World y grows upwards; view_y counts down from height 0. */
    const int y = (int16_t)(uint16_t)(0u - Ram16(0x0bc1 + slot) - src->view_y);
    int x0, y0, x1, y1;
    if (!Dkc1GhostBounds(pose, &x0, &y0, &x1, &y1)) continue;
    const bool flip = (look & 0x4000) != 0;
    if (flip) { const int t = x0; x0 = -x1; x1 = -t; }
    if (x + x1 <= 0 || x + x0 >= 256 || y + y1 <= 0 || y + y0 >= 224) continue;
    if (local->x == Ram16(0x0b19 + slot) && local->y == Ram16(0x0bc1 + slot) &&
        Ram16(0x0d45 + slot) == local->kong && p[11] == 255)
      p[11] = p[9];
    Put16(p + n, (unsigned)pose >> 2 | (flip ? 1u << 12 : 0));
    Put16(p + n + 2, Ram16(0x1ad3 + ((look >> 9) & 7) * 2));
    Put16(p + n + 4, (uint16_t)x);
    Put16(p + n + 6, (uint16_t)y);
    n += kActorBytes;
    p[9]++;
  }
  int bx[kMaxBananas], by[kMaxBananas];
  p[10] = (uint8_t)Dkc1GameBananas(bx, by, kMaxBananas);
  for (int i = 0; i < p[10]; i++) { p[n++] = (uint8_t)bx[i]; p[n++] = (uint8_t)by[i]; }
  return n;
}

static SentBlock *SentAt(unsigned bx, unsigned by) {
  SentBlock *b = &s_sent[(by % kDown) * kAcross + bx % kAcross];
  if (b->bx != bx || b->by != by) {
    memset(b, 0, sizeof *b);
    b->bx = (uint16_t)bx;
    b->by = (uint16_t)by;
  }
  return b;
}

/* Fills the packet with the blocks that matter most: first those the others
 * never got, then sharper versions, then changed and old ones. */
static size_t PutBlocks(uint8_t *p, size_t n, size_t cap, const Source *src, bool fine,
                        bool early, int touch_ups) {
  const unsigned bx0 = src->view_x / kBlock, by0 = src->view_y / kBlock;
  int missing = 0;
  typedef struct { SentBlock *b; int score, covered, inside; uint8_t mean[3]; } Pick;
  static Pick pick[9 * 8];
  int count = 0;
  uint32_t px[256];
  for (unsigned j = 0; j < 8; j++)
    for (unsigned i = 0; i < 9; i++) {
      const unsigned bx = (bx0 + i) & 2047, by = (by0 + j) & 2047;
      const int x = (int16_t)(uint16_t)(bx * kBlock - src->view_x);
      const int y = (int16_t)(uint16_t)(by * kBlock - src->view_y);
      if (x >= 256 || y >= 224) continue;
      Pick q = {.b = SentAt(bx, by)};
      q.covered = ReadBlock(src, bx, by, 8, px, q.mean);
      const uint32_t age = s_frame - q.b->when;
      /* How much of it lies inside the picture, 0-32 each way. */
      int across = src->width - (x + src->column), down = 224 - y;
      if (across > kBlock) across = kBlock;
      if (x + src->column < 0) across += x + src->column;
      if (down > kBlock) down = kBlock;
      if (y < 0) down += y;
      const int inside = across * down;
      if (!q.covered) continue;
      if (!q.b->kind) {
        /* Wait until enough of it shows; the receiver stretches its
         * neighbour meanwhile. */
        if (across < (early ? 16 : 30) && s_frame - s_arrived > 60) continue;
        if (across < 1 || down < 1) continue;
        q.score = 1000000 + inside;
        missing++;
      } else if (inside >= 30 * 30 && q.b->inside < 28 * 28) {
        q.score = 900000; /* now all of it can be seen */
      } else {
        int moved = 0;
        for (int c = 0; c < 3; c++) moved += abs((int)q.mean[c] - q.b->mean[c]);
        if (moved > 24 && age > (src->mask ? 40u : 3u)) q.score = 60000 + moved;
        else if (q.covered > q.b->covered + 8 && age > 10) q.score = 150000 + q.covered;
        else if (fine && q.b->kind == 1 && q.covered >= 32) q.score = 100000;
        else if (age > kRefreshFrames) q.score = (int)(age < 40000 ? age : 40000);
        else continue;
      }
      q.inside = inside;
      pick[count++] = q;
    }
  while (count > 0) {
    int best = 0;
    for (int i = 1; i < count; i++) if (pick[i].score > pick[best].score) best = i;
    Pick q = pick[best];
    pick[best] = pick[--count];
    if (q.score < 900000 && touch_ups-- <= 0) break;
    const bool sharp = fine && (q.b->kind || missing <= 3);
    const size_t need = sharp ? kFineBytes : kCoarseBytes;
    if (n + need > cap) break;
    uint8_t mean[3];
    const int covered = ReadBlock(src, q.b->bx, q.b->by, sharp ? 16 : 8, px, mean);
    const uint32_t at = q.b->bx | (uint32_t)q.b->by << 11 | (sharp ? 1u << 22 : 0);
    p[n] = (uint8_t)at; p[n + 1] = (uint8_t)(at >> 8); p[n + 2] = (uint8_t)(at >> 16);
    PackCells(p + n + 3, px, sharp ? 16 : 8);
    n += need;
    q.b->kind = sharp ? 2 : 1;
    q.b->covered = (uint8_t)covered;
    q.b->inside = (uint16_t)q.inside;
    memcpy(q.b->mean, q.mean, 3);
    q.b->when = s_frame;
  }
  return n;
}

static uint32_t Interval(void) {
  int players = 0;
  for (int i = 0; i < kDkc1NetMaxPlayers; i++) if (Dkc1NetGetPeer(i)) players++;
  /* A new place fills in faster. */
  if (s_settled >= kSettleFrames && s_frame - s_arrived < 90) return 3;
  return players <= 4 ? 4 : players <= 8 ? 5 : 6;
}
bool Dkc1ScreensDue(void) {
  return (s_frame + 1) % (s_watched ? Interval() : 30) == 0;
}
void Dkc1ScreensSkipped(void) {
  s_frame++;
  s_settled++;
}

void Dkc1ScreensFrame(const uint32_t *pixels, size_t pitch, int width,
                      const Dkc1NetPlayerState *local, int camera_x, int world_y0) {
  s_frame++;
  if (s_viewing) { s_watched = true; s_watched_at = s_frame; }
  if (s_watched && s_frame - s_watched_at > kWatchFrames) s_watched = false;
  const Dkc1NetMode mode = Dkc1NetGetMode();
  const bool online = mode == kDkc1NetHosting || mode == kDkc1NetConnected;
  const bool work = s_watched && (online || s_viewing) && mode != kDkc1NetConnecting;
  g_dkc1_line_drawn = work ? LineDrawn : NULL;
  if (!work) { s_place = 0xffffffffu; return; }

  int players = 0;
  uint32_t present = 0;
  for (int i = 0; i < kDkc1NetMaxPlayers; i++)
    if (Dkc1NetGetPeer(i)) { present |= 1u << i; players++; }
  const uint32_t place = local->in_level ? 0x10000u | local->entrance
      : 0x20000u | (uint32_t)(g_ppu->bgmode & 7) << 8 | g_ppu->bgXsc[0];
  if (place != s_place) {
    s_place = place;
    s_epoch++;
    s_settled = 0;
    s_arrived = s_frame;
    memset(s_sent, 0, sizeof s_sent);
  }
  if (present & ~s_present_mask) memset(s_sent, 0, sizeof s_sent); /* somebody new */
  s_present_mask = present;
  /* Colours are only true at a steady brightness. */
  static uint8_t light;
  const uint8_t now = PPU_forcedBlank(g_ppu) ? 0 : (uint8_t)PPU_brightness(g_ppu);
  if (now != light || now < 8) s_settled = 0;
  else s_settled++;
  light = now;

  const uint32_t every = players <= 4 ? 4 : players <= 8 ? 5 : 6;
  if (s_frame % Interval()) return;
  Source src = {.px = pixels, .pitch = pitch / 4, .width = width};
  const int extra = Dkc1VideoExtra();
  if (local->in_level) {
    src.view_x = (uint16_t)camera_x;
    src.view_y = (uint16_t)(0 - world_y0);
    src.column = extra - Dkc1VideoPresentationBias();
    src.mask = true;
  } else {
    src.column = extra;
  }
  uint8_t p[kMaxPayload];
  size_t n = PutScene(p, &src, local);
  if (s_settled >= kSettleFrames) {
    const size_t cap = players <= 4 ? 500 : players <= 8 ? 400 : 280;
    const bool fine = players <= 8 || (s_frame / every) % 3 == 0;
    n = PutBlocks(p, n, cap, &src, fine, players <= 8, players <= 4 ? 2 : 1);
  }
  if (online) Dkc1NetSendScreen(p, n);
  if (s_viewing) Dkc1ScreensReceive(online ? Dkc1NetLocalId() : 0, p, n);
}

/* Receiving --------------------------------------------------------------- */

void Dkc1ScreensReceive(int id, const uint8_t *p, size_t len) {
  if (id < 0 || id >= kDkc1NetMaxPlayers || len < kFixed || p[0] != kVersion) return;
  if (p[1] & 1 && id != Dkc1NetLocalId()) { s_watched = true; s_watched_at = s_frame; }
  if (!s_viewing) return;
  const size_t scene = kFixed + (size_t)p[9] * kActorBytes + (size_t)p[10] * 2;
  if (p[9] > kMaxActors || p[10] > kMaxBananas || len < scene) return;
  if (!s_screens[id]) s_screens[id] = calloc(1, sizeof(Screen));
  Screen *s = s_screens[id];
  if (!s) return;
  const bool stale = s->known && s_frame - s->when > 120;
  if (s->known && !stale && (int8_t)(uint8_t)(p[12] - s->sequence) <= 0) return; /* late */
  if (!s->known || s->epoch != p[2])
    for (int i = 0; i < kAcross * kDown; i++) s->blocks[i].kind = 0;
  s->known = s->fresh = true;
  s->when = s_frame;
  s->flags = p[1]; s->epoch = p[2]; s->brightness = p[3] & 15;
  s->view_x = (uint16_t)Get16(p + 4); s->view_y = (uint16_t)Get16(p + 6);
  s->lives = p[8]; s->actors = p[9]; s->bananas = p[10]; s->lead = p[11];
  s->sequence = p[12];
  const uint8_t *q = p + kFixed;
  for (int i = 0; i < s->actors; i++, q += kActorBytes) {
    const unsigned v = Get16(q);
    s->actor[i] = (Actor){.pose = (uint16_t)((v & 0xfff) << 2), .palette = (uint16_t)Get16(q + 2),
                          .x = (int16_t)Get16(q + 4), .y = (int16_t)Get16(q + 6),
                          .flip = (v >> 12) & 1};
  }
  memcpy(s->banana, q, (size_t)s->bananas * 2);
  q += (size_t)s->bananas * 2;
  const uint8_t *end = p + len;
  while (end - q >= kCoarseBytes) {
    const uint32_t at = q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16;
    const bool fine = (at >> 22) & 1;
    if (end - q < (fine ? kFineBytes : kCoarseBytes)) break;
    const unsigned bx = at & 2047, by = (at >> 11) & 2047;
    KeptBlock *b = &s->blocks[(by % kDown) * kAcross + bx % kAcross];
    b->bx = (uint16_t)bx; b->by = (uint16_t)by;
    b->kind = fine ? 2 : 1;
    q = UnpackCells(q + 3, b->px, fine ? 16 : 8);
  }
}

bool Dkc1ScreensInfo(int id, Dkc1ScreenInfo *info) {
  if (id < 0 || id >= kDkc1NetMaxPlayers || !s_screens[id] || !s_screens[id]->known) return false;
  const Screen *s = s_screens[id];
  if (Dkc1NetGetMode() != kDkc1NetOff && !Dkc1NetGetPeer(id)) {
    s_screens[id]->known = false; /* he left */
    return false;
  }
  info->age = (int)(s_frame - s->when);
  info->lives = s->lives;
  info->in_level = (s->flags & 2) != 0;
  return true;
}

static void Dim(uint32_t *px, int count, unsigned brightness) {
  for (int i = 0; i < count; i++) {
    const uint32_t c = px[i];
    px[i] = ((c >> 16 & 255) * brightness / 15) << 16 |
            ((c >> 8 & 255) * brightness / 15) << 8 | (c & 255) * brightness / 15;
  }
}

static void Compose(Screen *s, const Dkc1NetPlayerState *state) {
  enum { W = kDkc1ScreenWidth, H = kDkc1ScreenHeight };
  for (int y = 0; y < H; y++) {
    const unsigned wy = (uint16_t)(s->view_y + y * 2);
    uint32_t *row = s->picture + y * W;
    int first = -1, last = -1;
    for (int x = 0; x < W; x++) {
      const unsigned wx = (uint16_t)(s->view_x + x * 2);
      const unsigned bx = wx / kBlock, by = wy / kBlock;
      const KeptBlock *b = &s->blocks[(by % kDown) * kAcross + bx % kAcross];
      if (!b->kind || b->bx != bx || b->by != by) {
        /* Not here yet: stretch what is next to it. */
        row[x] = last >= 0 ? row[last] : y ? row[x - W] : 0x181c28;
        continue;
      }
      row[x] = b->kind == 2 ? b->px[(wy % kBlock) / 2 * 16 + (wx % kBlock) / 2]
                            : b->px[(wy % kBlock) / 4 * 8 + (wx % kBlock) / 4];
      if (first < 0) {
        first = x;
        for (int k = 0; k < x; k++) row[k] = row[x];
      }
      last = x;
    }
  }
  static const char *const kBanana[4] = {"  #", "  #", " ##", "## "};
  for (int i = 0; i < s->bananas; i++)
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 3; x++) {
        const int px = s->banana[i][0] / 2 + x, py = s->banana[i][1] / 2 + y;
        if (kBanana[y][x] == '#' && px < W && py < H)
          s->picture[py * W + px] = x + y > 2 ? 0xffe040 : 0xd8a010;
      }
  for (int i = s->actors - 1; i >= 0; i--) { /* the Kongs come first: in front */
    const Actor *a = &s->actor[i];
    if (i == s->lead && state && state->skin[0] &&
        Dkc1GhostSkinDrawHalf(s->picture, W, H, a->x + state->skin_dx, a->y + state->skin_dy,
                              state->skin, state->skin_frame, state->skin_flip, state->kong,
                              a->palette))
      continue;
    Dkc1GhostDrawHalf(s->picture, W, H, a->x, a->y, a->pose, a->flip, a->palette);
  }
  if (s->brightness < 15) Dim(s->picture, W * H, s->brightness);
}

const uint32_t *Dkc1ScreensPicture(int id, const Dkc1NetPlayerState *state) {
  Dkc1ScreenInfo info;
  if (!Dkc1ScreensInfo(id, &info)) return NULL;
  Screen *s = s_screens[id];
  if (s->fresh) { Compose(s, state); s->fresh = false; }
  return s->picture;
}
