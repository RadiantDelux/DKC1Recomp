/* Shared world mode: see dkc1_coop_world.h. */
#include "dkc1_coop_world.h"

#include "common_rtl.h"
#include "dkc1_spawn.h"

#include <stdio.h>
#include <string.h>

enum {
  kProgress = 0x0583,     /* per-level table, 256 bytes */
  kMapLocation = 0x0563,  /* non-zero once a game file is being played */
  kEntrance = 0x003e,
  kSpawned = 0x192b,      /* per record: actor slot, 0 = may spawn */
  kSpriteId = 0x0d45,
  kSource = 0x15fd,       /* per actor: its record, or >= $8000 */
  kXPos = 0x0b19,
  kYPos = 0x0bc1,
  kAttr = 0x0c69,
  kPaletteUse = 0x1ae3,   /* BD:F2DA */
  kPaletteSlot = 0x1ad3,
  kVramSlot = 0x1a6f,     /* BD:F38C */
  kFirstSlot = 0x02,
  kLastSlot = 0x32,
  kEntranceCount = 0xe6,
  kRecords = 256,
  kNoRecord = 0xffff,
  kGoneMarker = kLastSlot, /* any slot number: like a defeated record */
  kMassVanish = 4,         /* more at once is a level reload, not play */
  kSettleFrames = 30,      /* ignore the first frames in a room */
  kTouchX = 40, kTouchY = 48,
};

static struct {
  uint16_t room;
  int settle;
  uint16_t prev[kLastSlot + 2]; /* record held by each slot last frame */
  uint8_t consumed[kDkc1NetConsumedSize];
  bool type1[kRecords];         /* placed enemy or item that is shared */
} s;

/* Shared objects: enemies that can be defeated and items that are taken.
 * Helpers that remove themselves (sprite $6F at a level's start, cameras,
 * spawners), barrels, animal crates and invincible enemies stay local. */
static bool SharedSprite(int id) {
  switch (id) {
  case 0x05: case 0x06: case 0x0e: case 0x19: case 0x1a: case 0x29:
  case 0x2f: case 0x46: case 0x4b: case 0x4d: case 0x4f: case 0x50:
  case 0x53: case 0x54: case 0x55: case 0x56: case 0x68: case 0x78:
    return true; /* Kritter ... Grey Krusha */
  case 0x15: case 0x16: case 0x2c: case 0x34: case 0x42: case 0x45:
  case 0x76:
    return true; /* bananas, KONG letters, balloons, animal tokens */
  default:
    return false;
  }
}

static uint16_t Rd16(uint32_t a) {
  return (uint16_t)(g_ram[a & 0x1ffff] | (g_ram[(a + 1) & 0x1ffff] << 8));
}
static void Wr16(uint32_t a, uint16_t v) {
  g_ram[a & 0x1ffff] = (uint8_t)v;
  g_ram[(a + 1) & 0x1ffff] = (uint8_t)(v >> 8);
}
static uint16_t Rom16(uint32_t addr) {
  const uint8_t *p = RomPtr(addr);
  return p ? (uint16_t)(p[0] | (p[1] << 8)) : 0;
}

static uint16_t RoomOf(uint16_t entrance) {
  if (entrance >= kEntranceCount) return 0;
  const uint16_t table = Rom16(0xbd8000u + (uint32_t)entrance * 2u);
  return table >= 0x8000 ? table : 0;
}

static void EnterRoom(uint16_t room) {
  s.room = room;
  s.settle = kSettleFrames;
  memset(s.consumed, 0, sizeof s.consumed);
  memset(s.type1, 0, sizeof s.type1);
  for (int i = 0; i < (int)(sizeof s.prev / sizeof *s.prev); i++) s.prev[i] = kNoRecord;
  if (!room) return;
  /* Same walk as the object loader: 8-byte records, type 0 ends. */
  for (int r = 0; r < kRecords; r++) {
    const uint32_t rec = (uint16_t)(room + r * 8);
    if (rec < room) break;
    const uint16_t type = Rom16(0xbd0000u | rec);
    if (type == 0 || type > 0x20) break;
    s.type1[r] = type == 1 &&
                 SharedSprite(Dkc1SpawnInitializerSprite(Rom16(0xbd0000u | (uint16_t)(rec + 6))));
  }
}

uint16_t Dkc1CoopPlace(uint16_t entrance) {
  const uint8_t *p = RomPtr(0xbcbabau + (entrance & 0xff));
  return p ? *p : entrance;
}

void Dkc1CoopWorldReset(void) {
  memset(&s, 0, sizeof s);
  EnterRoom(0);
}

static bool Bit(const uint8_t *bits, int r) { return (bits[r >> 3] >> (r & 7)) & 1; }
static void SetBit(uint8_t *bits, int r) { bits[r >> 3] |= (uint8_t)(1u << (r & 7)); }

static int LiveSlot(int r) {
  for (int slot = kFirstSlot; slot <= kLastSlot; slot += 2)
    if (Rd16(kSpriteId + slot) && Rd16(kSource + slot) == r) return slot;
  return -1;
}

void Dkc1CoopWorldFrame(bool in_level, uint16_t player_x, uint16_t player_y,
                        Dkc1NetWorld *local) {
  (void)player_x;
  (void)player_y;
  const uint16_t room = in_level ? RoomOf(Rd16(kEntrance)) : 0;
  if (room != s.room) EnterRoom(room);
  uint16_t now[kLastSlot + 2];
  int vanished[kMassVanish + 1], count = 0;
  for (int slot = kFirstSlot; slot <= kLastSlot; slot += 2) {
    const uint16_t src = Rd16(kSource + slot);
    now[slot] = room && Rd16(kSpriteId + slot) && src < kRecords ? src : kNoRecord;
    const uint16_t r = s.prev[slot];
    if (r == kNoRecord || r == now[slot] || !s.type1[r]) continue;
    /* Gone from its slot but still marked as spawned: used up. */
    if (g_ram[kSpawned + r] && LiveSlot(r) < 0 && count <= kMassVanish)
      vanished[count++] = r;
  }
  if (s.settle > 0) {
    s.settle--;
  } else if (count <= kMassVanish - 1) {
    for (int i = 0; i < count; i++) SetBit(s.consumed, vanished[i]);
  }
  memcpy(s.prev, now, sizeof s.prev);

  memset(local, 0, sizeof *local);
  local->room = room;
  memcpy(local->consumed, s.consumed, sizeof local->consumed);
  if (Rd16(kMapLocation)) {
    local->has_progress = 1;
    memcpy(local->progress, &g_ram[kProgress], kDkc1NetProgressSize);
  }
}

/* BD:F476 for one slot: release its palette and sprite VRAM slots, then
 * the actor. */
static int FreeActor(int slot) {
  const uint16_t attr = Rd16(kAttr + slot);
  const uint16_t pal = (uint16_t)((attr >> 8) & 0x0e);
  const uint16_t use = (uint16_t)(Rd16(kPaletteUse + pal) - 1);
  Wr16(kPaletteUse + pal, use);
  if ((int16_t)use <= 0) Wr16(kPaletteSlot + pal, 0);
  Wr16(kVramSlot + ((attr & 0x01e0) >> 4), 0);
  Wr16(kSpriteId + slot, 0);
  Wr16(kSource + slot, 0);
  return 5;
}

int Dkc1CoopWorldApply(const Dkc1NetWorld *merged, uint16_t player_x,
                       uint16_t player_y) {
  int writes = 0;
  if (merged->has_progress && Rd16(kMapLocation)) {
    for (int i = 0; i < kDkc1NetProgressSize; i++) {
      const uint8_t v = g_ram[kProgress + i];
      if ((v | merged->progress[i]) != v) {
        g_ram[kProgress + i] = v | merged->progress[i];
        writes++;
      }
    }
    if (writes) fprintf(stderr, "[net] shared: %d progress bytes from others\n", writes);
  }
  if (!s.room || merged->room != s.room) return writes;
  for (int r = 0; r < kRecords; r++) {
    if (!Bit(merged->consumed, r) || !s.type1[r]) continue;
    const bool known = Bit(s.consumed, r);
    SetBit(s.consumed, r);
    const int slot = LiveSlot(r);
    if (!known)
      fprintf(stderr, "[net] shared: object %d used up by another player%s\n", r,
              slot >= 0 ? " (removing it)" : "");
    if (slot >= 0) {
      const int dx = (int)Rd16(kXPos + slot) - (int)player_x;
      const int dy = (int)Rd16(kYPos + slot) - (int)player_y;
      if (dx > -kTouchX && dx < kTouchX && dy > -kTouchY && dy < kTouchY)
        continue; /* maybe held or ridden: try again later */
      writes += FreeActor(slot);
      s.prev[slot] = kNoRecord;
      if (!g_ram[kSpawned + r]) { g_ram[kSpawned + r] = kGoneMarker; writes++; }
    } else if (!g_ram[kSpawned + r]) {
      g_ram[kSpawned + r] = kGoneMarker;
      writes++;
    }
  }
  return writes;
}
