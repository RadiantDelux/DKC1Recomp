/* Live start-menu backdrop (see the header).
 *
 * Route, from the clean-SRAM controller route in recipes/route_jungle.dks:
 * Start pulses take the game from power-on through the title and file
 * select into a new game, which ends on the world map at Jungle Hijinxs
 * ($003E = $0016). That map is saved. For each scene the map state is
 * restored, both Kongs are put in the party ($0579 bit 0), Start enters the
 * level and, as the map fades out, the entrance in $003E is swapped for a
 * random level, as dkc.warp_next does.
 *
 * In the level, enemies and hazards are removed as they appear (released
 * like a defeated actor, BD:F476, with their record marked used so the
 * scanner does not bring them back). While the scene is still hidden the
 * Kongs walk left, with the game's own physics, until Donkey is near the
 * left edge of the view, clear of the centred menu, and Diddy has caught up
 * on his right; each stands on the real ground there. Then both are parked
 * in state $0C (BF:8FB9, a bare RTL: no movement, no animation script) and
 * play the cast-stage routine from the end of the credits, frame by frame:
 * kCreditsDiddy and kCreditsDonkey are the sprite poses ($0D11) and facing
 * the two credits actors show while they perform in place (credits frames
 * 9600-10119 and 10313-10915, counted from the first frame of the credits;
 * the stretch where Diddy walks off and back is left out). Donkey is on
 * the left there too. A scene ends after about 40 seconds, and the next
 * one starts from the map snapshot. */
#include "dkc1_title_scene.h"

#include "common_rtl.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
  kPadStart = 0x0008, kPadLeft = 0x0040,
  kLeftSpot = 10,        /* Donkey stops this far into the view */
  kWalkTimeout = 150,
  kBootTimeout = 6000,   /* frames from power-on to the world map */
  kMapSettle = 90,       /* full-brightness frames before saving the map */
  kEnterTimeout = 2400,
  kSettleTimeout = 120,
  kSceneFrames = 2400,   /* about 40 seconds per level */
  kFadeFrames = 45,      /* the music fades out over a scene's last frames */
  kOutOfLevelEnd = 30,
  kCamera = 0x088b,      /* left edge of the 256-pixel view */
};

/* Main entrances of land levels where, after the walk to the left, both
 * Kongs stand in view on the ground beside the centred menu. Each one was
 * checked in a capture. Left out: bosses, water levels, levels that start on
 * something that moves by itself or in the dark, and the levels where one
 * of the Kongs ended up behind the menu, behind scenery or below the bottom
 * of the screen (0x0d, 0x24, 0x42, 0x43, 0xa5, 0xd0, 0xd9), or whose scene
 * was not ready in time (0x16, 0x31, 0xa4, 0xa7). */
static const uint16_t kLevels[] = {
    0x07, 0x0a, 0x0c, 0x12, 0x17, 0x18, 0x40, 0x6d, 0xce, 0xea};

/* Actor WRAM (per slot, slots $02..$32 step 2; Donkey is $02, Diddy $04). */
enum {
  kSpriteId = 0x0d45, kSource = 0x15fd, kSpawned = 0x192b, kXPos = 0x0b19,
  kYPos = 0x0bc1, kAttr = 0x0c69, kPaletteUse = 0x1ae3, kPaletteSlot = 0x1ad3,
  kVramSlot = 0x1a6f, kState = 0x1029, kAnim = 0x10d1, kXSpeed = 0x11a1,
  kYSpeed = 0x0e89, kParty = 0x0579, kDiddysHat = 0x07,
  kFirstSlot = 0x06, kLastSlot = 0x32,
  kDonkey = 0x02, kDiddy = 0x04, kDiddyAnimOffset = 0x68,
  kFlipX = 0x4000,       /* $0C69 high byte is YXPPCCCT */
  kPose = 0x0d11,        /* NorSpr_CurrentPose: the sprite frame shown */
  kStateParked = 0x0c,   /* BF:8FB9, a bare RTL */
  kAnimIdle = 0x01,
};

/* Enemies and the things they throw or drop (names from
 * tools/data/dkc1_sprites.txt). */
static bool Hazard(uint16_t id) {
  switch (id) {
    case 0x05: case 0x06: case 0x0e: case 0x10: case 0x19: case 0x1a:
    case 0x20: case 0x28: case 0x29: case 0x2e: case 0x2f: case 0x46:
    case 0x4b: case 0x4c: case 0x4d: case 0x4f: case 0x50: case 0x53:
    case 0x54: case 0x55: case 0x56: case 0x57: case 0x61: case 0x62:
    case 0x68: case 0x71: case 0x78:
      return true;
    default:
      return false;
  }
}

/* The cast-stage routine: pose, facing (1: X flip in the credits) and
 * frames, run-length encoded. Recorded from the credits actors ($77) while
 * Diddy and Donkey perform in place; see the comment at the top. */
typedef struct { uint16_t pose; uint8_t flip, frames; } CreditsPose;
static const CreditsPose kCreditsDiddy[] = {
    {0xfa0, 1, 1}, {0xfa4, 1, 4}, {0xfa8, 1, 4}, {0xfac, 1, 4}, {0xfb0, 1, 4},
    {0xfb4, 1, 4}, {0xfb8, 1, 4}, {0xfb4, 1, 4}, {0xfb0, 1, 4}, {0xfb4, 1, 4},
    {0xfb8, 1, 4}, {0xfb4, 1, 4}, {0xfb0, 1, 4}, {0xfb4, 1, 4}, {0xfb8, 1, 4},
    {0xfb4, 1, 4}, {0xfb0, 1, 4}, {0xfb4, 1, 4}, {0xfb8, 1, 29},
    {0xfbc, 1, 4}, {0xfc0, 1, 4}, {0xfc4, 1, 4}, {0xfc8, 1, 52},
    {0xfcc, 1, 4}, {0xfd0, 1, 13}, {0xfd4, 1, 3}, {0xfd8, 1, 17},
    {0xfdc, 1, 3}, {0xfe0, 1, 24}, {0xfe4, 1, 4}, {0xfe8, 1, 4},
    {0xfec, 1, 4}, {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3},
    {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3},
    {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3}, {0xff4, 1, 3},
    {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3},
    {0xff4, 1, 3}, {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3},
    {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3},
    {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3}, {0xff4, 1, 3},
    {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3},
    {0xff4, 1, 3}, {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3},
    {0xff8, 1, 3}, {0xff4, 1, 3}, {0xff0, 1, 3}, {0xff4, 1, 3}, {0xff8, 1, 3},
    {0xffc, 1, 3}, {0x1000, 1, 2}, {0x1004, 1, 2}, {0x1008, 1, 2},
    {0x100c, 1, 2}, {0x1010, 1, 41}, {0x100c, 1, 6}, {0x1008, 1, 6},
    {0x1004, 1, 6}, {0x1000, 1, 6}, {0x1014, 1, 4}, {0x1018, 1, 4},
    {0x101c, 1, 4}, {0x1020, 1, 4}, {0x1024, 1, 4}, {0x1028, 1, 21},
    {0x102c, 1, 4}, {0x1030, 1, 4}, {0x1034, 1, 4}, {0x1038, 1, 4},
    {0x103c, 1, 2}, {0xf88, 0, 3}, {0xf84, 0, 3}, {0xf80, 0, 3},
    {0xf7c, 0, 3}, {0xf78, 0, 3}, {0xf74, 0, 3}, {0xf70, 0, 3}, {0xf6c, 0, 3},
    {0xf68, 0, 3}, {0xf64, 0, 3}, {0xf60, 0, 3}, {0xf5c, 0, 3}, {0x954, 0, 4},
    {0x958, 0, 4}, {0x95c, 0, 4}, {0x960, 0, 4}, {0x964, 0, 4}, {0x968, 0, 1},
    {0x10a0, 0, 3}, {0x10a4, 0, 4}, {0x10a8, 0, 4}, {0x10ac, 0, 15},
    {0x10b0, 0, 3}, {0x10b4, 0, 3}, {0x10b8, 0, 3}, {0x10bc, 0, 3},
    {0x10c0, 0, 25}, {0x10bc, 0, 5}, {0x10b8, 0, 5}, {0x10b4, 0, 5},
    {0x10b0, 0, 9}, {0x10b4, 0, 1}, {0x10b8, 0, 1}, {0x10bc, 0, 1},
    {0x10c0, 0, 51}, {0x10c4, 0, 5}, {0x10c8, 0, 5}, {0x10cc, 0, 5},
    {0x10d0, 0, 5}, {0x10d4, 0, 11}, {0x10d8, 0, 4}, {0x10dc, 0, 4},
    {0x10e0, 0, 4}, {0x10e4, 0, 4}, {0x10e8, 0, 4}, {0x10ec, 0, 4},
    {0x10f0, 0, 4}, {0x10f4, 0, 4}, {0x10f8, 0, 5}, {0x10fc, 0, 5},
    {0x1100, 0, 5}, {0x10fc, 0, 5}, {0x10f8, 0, 5}, {0x10fc, 0, 5},
    {0x1100, 0, 5}, {0x10fc, 0, 5}, {0x10f8, 0, 5}, {0x10fc, 0, 5},
    {0x1100, 0, 5}, {0x10fc, 0, 5}, {0x10f8, 0, 5}, {0x10fc, 0, 5},
    {0x1100, 0, 5}, {0x10fc, 0, 5}, {0x10f8, 0, 5}, {0x10fc, 0, 5},
    {0x1100, 0, 5}, {0x10fc, 0, 5}, {0x10f8, 0, 5}, {0x10fc, 0, 5},
    {0x1100, 0, 4}, {0x1104, 0, 3}, {0x1108, 0, 3}, {0x110c, 0, 3},
    {0x1110, 0, 31}, {0x1114, 0, 3}, {0x1118, 0, 3}, {0x111c, 0, 3},
    {0x1120, 0, 21}, {0x1124, 0, 3}, {0x1128, 0, 3}, {0x112c, 0, 41},
    {0x1130, 0, 3}, {0x1134, 0, 3}, {0x1138, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1140, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1140, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1140, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1140, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1140, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1140, 0, 3}, {0x113c, 0, 3},
    {0x1140, 0, 3}, {0x1144, 0, 3}, {0x1148, 0, 6}, {0x114c, 0, 6},
    {0x1150, 0, 6}, {0x1154, 0, 3},
};
static const CreditsPose kCreditsDonkey[] = {
    {0x0d8, 1, 2}, {0x0dc, 1, 15}, {0x0d8, 1, 3}, {0x0d4, 1, 3},
    {0x0d0, 1, 3}, {0x0cc, 1, 3}, {0x0c8, 1, 5}, {0x0cc, 1, 3}, {0x0d0, 1, 3},
    {0x0d4, 1, 3}, {0x0d8, 1, 3}, {0x0dc, 1, 10}, {0x2084, 1, 4},
    {0x2088, 1, 4}, {0x208c, 1, 4}, {0x2090, 1, 4}, {0x2094, 1, 4},
    {0x2098, 1, 61}, {0x209c, 1, 4}, {0x20a0, 1, 4}, {0x20a4, 1, 67},
    {0x20a8, 1, 4}, {0x20ac, 1, 4}, {0x20b0, 1, 4}, {0x20b4, 1, 4},
    {0x20b0, 1, 4}, {0x20b4, 1, 4}, {0x20b8, 1, 4}, {0x20b4, 1, 4},
    {0x20b0, 1, 4}, {0x20b4, 1, 4}, {0x20b8, 1, 4}, {0x20b4, 1, 4},
    {0x20b0, 1, 4}, {0x20b4, 1, 4}, {0x20b8, 1, 4}, {0x20b4, 1, 4},
    {0x20b0, 1, 4}, {0x20b4, 1, 4}, {0x20b8, 1, 4}, {0x20b4, 1, 4},
    {0x20b0, 1, 4}, {0x20b4, 1, 4}, {0x20b8, 1, 4}, {0x20b4, 1, 4},
    {0x20b0, 1, 4}, {0x20b4, 1, 4}, {0x20b8, 1, 4}, {0x20bc, 1, 4},
    {0x20c0, 1, 4}, {0x20c4, 1, 4}, {0x20c8, 1, 4}, {0x20cc, 1, 18},
    {0x20d0, 1, 4}, {0x20d4, 1, 4}, {0x20d8, 1, 18}, {0x20dc, 1, 5},
    {0x20e0, 1, 11}, {0x20e4, 1, 4}, {0x20e8, 1, 4}, {0x20ec, 1, 4},
    {0x20f0, 1, 4}, {0x20f4, 1, 4}, {0x20f8, 1, 3}, {0x20fc, 1, 3},
    {0x2100, 1, 3}, {0x2104, 1, 3}, {0x2108, 1, 3}, {0x2104, 1, 3},
    {0x2100, 1, 3}, {0x20fc, 1, 3}, {0x20f8, 1, 3}, {0x20fc, 1, 3},
    {0x2100, 1, 3}, {0x2104, 1, 3}, {0x2108, 1, 3}, {0x2104, 1, 3},
    {0x2100, 1, 3}, {0x20fc, 1, 3}, {0x20f8, 1, 3}, {0x20fc, 1, 3},
    {0x2100, 1, 3}, {0x2104, 1, 3}, {0x2108, 1, 3}, {0x2104, 1, 3},
    {0x2100, 1, 3}, {0x20fc, 1, 3}, {0x20f8, 1, 3}, {0x20fc, 1, 3},
    {0x2100, 1, 3}, {0x2104, 1, 3}, {0x2108, 1, 3}, {0x210c, 1, 4},
    {0x2110, 1, 4}, {0x2114, 1, 4}, {0x2118, 1, 4}, {0x0e0, 1, 1},
    {0x8ac, 0, 3}, {0x8b0, 0, 3}, {0x8b4, 0, 31}, {0x8b0, 0, 3},
    {0x8ac, 0, 3}, {0x0dc, 0, 3}, {0x8b8, 0, 4}, {0x8bc, 0, 4}, {0x8c0, 0, 3},
    {0x8c4, 0, 11}, {0x8c8, 0, 3}, {0x8cc, 0, 3}, {0x8d0, 0, 3},
    {0x8d4, 0, 57}, {0x8d8, 0, 5}, {0x8dc, 0, 5}, {0x8e0, 0, 5},
    {0x8e4, 0, 9}, {0x8e0, 0, 1}, {0x8dc, 0, 1}, {0x8d8, 0, 1},
    {0x8d4, 0, 55}, {0x8d8, 0, 1}, {0x8dc, 0, 1}, {0x8e0, 0, 1},
    {0x8e4, 0, 3}, {0x8e8, 0, 3}, {0x8ec, 0, 3}, {0x8f0, 0, 4},
    {0x8f4, 0, 14}, {0x8f8, 0, 6}, {0x8fc, 0, 6}, {0x900, 0, 6},
    {0x904, 0, 6}, {0x908, 0, 6}, {0x90c, 0, 4}, {0x910, 0, 4}, {0x914, 0, 3},
    {0x918, 0, 3}, {0x91c, 0, 3}, {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3},
    {0x91c, 0, 3}, {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3}, {0x91c, 0, 3},
    {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3}, {0x91c, 0, 3}, {0x918, 0, 3},
    {0x914, 0, 3}, {0x910, 0, 4}, {0x90c, 0, 4}, {0x910, 0, 4}, {0x914, 0, 3},
    {0x918, 0, 3}, {0x91c, 0, 3}, {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3},
    {0x91c, 0, 3}, {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3}, {0x91c, 0, 3},
    {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3}, {0x91c, 0, 3}, {0x918, 0, 3},
    {0x914, 0, 3}, {0x910, 0, 4}, {0x90c, 0, 4}, {0x910, 0, 4}, {0x914, 0, 3},
    {0x918, 0, 3}, {0x91c, 0, 3}, {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3},
    {0x91c, 0, 3}, {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3}, {0x91c, 0, 3},
    {0x918, 0, 3}, {0x914, 0, 3}, {0x918, 0, 3}, {0x91c, 0, 3}, {0x920, 0, 4},
    {0x924, 0, 4}, {0x928, 0, 21}, {0x92c, 0, 4}, {0x930, 0, 4},
    {0x934, 0, 4}, {0x938, 0, 4}, {0x93c, 0, 4}, {0x940, 0, 5}, {0x944, 0, 5},
    {0x948, 0, 5}, {0x944, 0, 5}, {0x940, 0, 5}, {0x944, 0, 5}, {0x948, 0, 5},
    {0x944, 0, 5}, {0x940, 0, 5}, {0x944, 0, 5}, {0x948, 0, 5}, {0x944, 0, 5},
    {0x940, 0, 5}, {0x944, 0, 5}, {0x948, 0, 5}, {0x944, 0, 5}, {0x940, 0, 3},
    {0x944, 0, 3}, {0x948, 0, 4}, {0x94c, 0, 4}, {0x950, 0, 4}, {0x0e0, 0, 1},
};

typedef struct { const CreditsPose *run; int count, index, left; } Track;

enum { kOff, kBoot, kEnter, kWalk, kSettle, kShow, kFailed };

static struct {
  int phase;
  uint8_t *power_on, *map;
  size_t power_on_size, map_size;
  uint32_t rng;
  long frames;       /* in this phase */
  int settle;        /* kBoot: frames at full brightness on the map */
  bool fading;       /* kEnter: the map fade began and $003E was swapped */
  int out_frames;
  Track track[2];   /* Donkey, Diddy */
  int last_x, stuck;
  bool live;
  bool hidden;      /* the last frame run was not shown */
  bool reshown;     /* shown again after hidden frames, not yet taken */
} s;

static uint32_t Rand(void) {
  s.rng ^= s.rng << 13;
  s.rng ^= s.rng >> 17;
  s.rng ^= s.rng << 5;
  return s.rng;
}

static uint16_t Ram16(uint32_t a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static void SetRam16(uint32_t a, uint16_t v) {
  g_ram[a] = (uint8_t)v;
  g_ram[a + 1] = (uint8_t)(v >> 8);
}
static bool InLevel(void) { return g_ram[0x00d5] != 0; }
static int Brightness(void) { return g_ram[0x051a] & 0x0f; }
static bool BothKongs(void) {
  return (Ram16(kParty) & 1) && Ram16(kSpriteId + kDonkey) == 1 &&
         Ram16(kSpriteId + kDiddy) == 2;
}
/* Donkey-numbered animation, as the partner celebration reads it. */
static uint16_t KongAnim(int slot) {
  const uint16_t anim = Ram16(kAnim + slot);
  if (slot != kDiddy) return anim;
  return anim > kDiddyAnimOffset ? (uint16_t)(anim - kDiddyAnimOffset) : 0;
}

static uint8_t *Save(size_t *size) {
  const size_t n = RtlSaveSnapshotToMemory(NULL, 0);
  uint8_t *data = n ? malloc(n) : NULL;
  if (data && RtlSaveSnapshotToMemory(data, n) != n) {
    free(data);
    data = NULL;
  }
  *size = data ? n : 0;
  return data;
}

/* BD:F476 for one slot: release its palette and sprite VRAM slots, then
 * the actor; its level record stays marked as spawned, like a defeated
 * enemy's, so it does not come back. */
static void ClearHazards(void) {
  for (int slot = kFirstSlot; slot <= kLastSlot; slot += 2) {
    const uint16_t id = Ram16(kSpriteId + slot);
    if (!Hazard(id) && id != kDiddysHat) continue; /* a stray cap too */
    const uint16_t record = Ram16(kSource + slot);
    if (record < 0x100 && !g_ram[kSpawned + record]) g_ram[kSpawned + record] = kLastSlot;
    const uint16_t attr = Ram16(kAttr + slot);
    const uint16_t pal = (uint16_t)((attr >> 8) & 0x0e);
    const uint16_t use = (uint16_t)(Ram16(kPaletteUse + pal) - 1);
    SetRam16(kPaletteUse + pal, use);
    if ((int16_t)use <= 0) SetRam16(kPaletteSlot + pal, 0);
    SetRam16(kVramSlot + ((attr & 0x01e0) >> 4), 0);
    SetRam16(kSpriteId + slot, 0);
    SetRam16(kSource + slot, 0);
  }
}

static void StartTrack(Track *t, const CreditsPose *run, int count) {
  t->run = run;
  t->count = count;
  t->index = 0;
  t->left = run[0].frames;
}

static const CreditsPose *Step(Track *t) {
  if (t->left <= 0) {
    t->index = (t->index + 1) % t->count;
    t->left = t->run[t->index].frames;
  }
  t->left--;
  return &t->run[t->index];
}

static void ShowKong(int slot, const CreditsPose *p) {
  SetRam16(kState + slot, kStateParked);
  SetRam16(kXSpeed + slot, 0);
  SetRam16(kYSpeed + slot, 0);
  SetRam16(kPose + slot, p->pose);
  const uint16_t attr = Ram16(kAttr + slot);
  SetRam16(kAttr + slot, p->flip ? attr | kFlipX : attr & ~kFlipX);
}

static void ShowFrame(void) {
  ShowKong(kDonkey, Step(&s.track[0]));
  ShowKong(kDiddy, Step(&s.track[1]));
}

static void BeginEnter(void) {
  if (!RtlLoadSnapshotFromMemory(s.map, s.map_size)) {
    s.phase = kFailed;
    return;
  }
  SetRam16(kParty, Ram16(kParty) | 1); /* both Kongs in the level */
  s.phase = kEnter;
  s.frames = 0;
  s.fading = false;
}

static void Begin(int phase) {
  s.phase = phase;
  s.frames = 0;
}

bool Dkc1TitleSceneStart(unsigned seed) {
  Dkc1TitleSceneStop();
  memset(&s, 0, sizeof s);
  s.rng = seed ? seed : 0x9e3779b9u;
  s.hidden = true;
  s.power_on = Save(&s.power_on_size);
  if (!s.power_on) return false;
  /* The scene plays a new game: it never reads or changes the saves. */
  if (g_sram && g_sram_size > 0) memset(g_sram, 0, (size_t)g_sram_size);
  s.phase = kBoot;
  return true;
}

bool Dkc1TitleSceneActive(void) { return s.phase != kOff; }
bool Dkc1TitleSceneLive(void) { return s.live; }

float Dkc1TitleSceneAudioGain(void) {
  if (s.phase != kShow) return 1.0f;
  const long left = kSceneFrames - s.frames;
  if (left >= kFadeFrames) return 1.0f;
  return left > 0 ? (float)left / kFadeFrames : 0.0f;
}

bool Dkc1TitleSceneTakeReshown(void) {
  const bool reshown = s.reshown;
  s.reshown = false;
  return reshown;
}

void Dkc1TitleSceneStop(void) {
  if (s.power_on && RtlLoadSnapshotFromMemory(s.power_on, s.power_on_size)) {
    /* A snapshot does not carry the host's audio pacing and SPC player
     * state; the reset the runtime uses at power-on does (1: keep SRAM). */
    RtlReset(1);
  }
  free(s.power_on);
  free(s.map);
  memset(&s, 0, sizeof s);
}

/* One emulated frame of the scene. Returns true when it is to be shown. */
static bool RunOne(void) {
  uint32_t input = 0;
  switch (s.phase) {
    case kBoot: /* Start through the title and file select into a new game */
      if (Ram16(0x003e) != 0x0016 || InLevel()) input = s.frames % 36 < 6 ? kPadStart : 0;
      break;
    case kEnter: input = !s.fading && s.frames % 38 < 8 ? kPadStart : 0; break;
    case kSettle: break;
    case kWalk: input = kPadLeft; break;
    case kShow: ShowFrame(); break;
    default: return false;
  }
  const int was_bright = Brightness();
  RtlRunFrame(input);
  s.frames++;
  if (s.phase >= kSettle && InLevel()) ClearHazards();
  switch (s.phase) {
    case kBoot:
      if (Ram16(0x003e) == 0x0016 && !InLevel() && Brightness() == 15) {
        if (++s.settle >= kMapSettle) {
          s.map = Save(&s.map_size);
          if (!s.map) { s.phase = kFailed; return false; }
          BeginEnter();
        }
      } else {
        s.settle = 0;
      }
      if (s.phase == kBoot && s.frames > kBootTimeout) s.phase = kFailed;
      return false;
    case kEnter:
      if (!s.fading && !InLevel() && was_bright == 15 && Brightness() < 15) {
        SetRam16(0x003e, kLevels[Rand() % (sizeof kLevels / sizeof *kLevels)]);
        s.fading = true;
      }
      if (InLevel() && Brightness() == 15 && BothKongs()) {
        s.last_x = -1;
        s.stuck = 0;
        Begin(kWalk);
      } else if (s.frames > kEnterTimeout) {
        BeginEnter();
      }
      return false;
    case kWalk: { /* hidden: left until Donkey is near the view's left edge */
      if (!InLevel() || !BothKongs()) { BeginEnter(); return false; }
      const int x = (int)Ram16(kXPos + kDonkey);
      s.stuck = x == s.last_x ? s.stuck + 1 : 0;
      s.last_x = x;
      if (x - (int)Ram16(kCamera) <= kLeftSpot || s.stuck > 10 || s.frames > kWalkTimeout)
        Begin(kSettle);
      return false;
    }
    case kSettle: /* hidden: both standing still on the ground */
      if (!InLevel() || !BothKongs()) { BeginEnter(); return false; }
      if ((KongAnim(kDonkey) == kAnimIdle && KongAnim(kDiddy) == kAnimIdle &&
           s.frames > 30) || s.frames > kSettleTimeout) {
        StartTrack(&s.track[0], kCreditsDonkey,
                   (int)(sizeof kCreditsDonkey / sizeof *kCreditsDonkey));
        StartTrack(&s.track[1], kCreditsDiddy,
                   (int)(sizeof kCreditsDiddy / sizeof *kCreditsDiddy));
        Begin(kShow);
      }
      return false;
    case kShow:
      s.out_frames = InLevel() ? 0 : s.out_frames + 1;
      if (s.frames > kSceneFrames || s.out_frames > kOutOfLevelEnd) {
        BeginEnter();
        return false;
      }
      return InLevel();
    default:
      return false;
  }
}

bool Dkc1TitleSceneStep(int max_hidden_frames) {
  for (int i = 0; i < max_hidden_frames && s.phase != kOff && s.phase != kFailed; i++) {
    if (RunOne()) {
      s.live = true;
      if (s.hidden) s.reshown = true;
      s.hidden = false;
      return true;
    }
    s.hidden = true;
  }
  return false;
}
