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
  uint8_t boss_target;          /* hits left according to everyone */
} s;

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

/* Shared bosses ------------------------------------------------------------
 * Every boss is sprite $70 (B6:D922 picks its code from $1029). Only the
 * ones whose hit counter is known are shared; the others stay local.
 *
 * Very Gnawty and Really Gnawty (states 5 and 6): $14F9 holds the hits
 * left (5), lowered when the hurt animation ends. $11A1 is non-zero while
 * the boss can be hit and $0EBD counts down its blinking after a hit.
 * A stomp sets $1595 = 1 and the boss's code takes it in B6:DB9B, but only
 * while the active Kong is above it, so a hit someone else landed is
 * replayed by doing what B6:DB9B does: stop the boss, start its blinking
 * and its hurt animation (BE:80AF; the next frame runs the script). The
 * boss's own code counts the hit when the animation ends, so it also falls
 * the normal way. One hit at a time. */
enum {
  kBossSprite = 0x70,
  kBossState = 0x1029,
  kBossHits = 0x14f9,
  kBossHittable = 0x11a1,
  kBossBlink = 0x0ebd,
  kBossContact = 0x1595,
  kBossAnim = 0x10d1,
  kBossAnimSpeed = 0x1139,
  kBossAnimTimer = 0x1105,
  kBossAnimScript = 0x116d,
  kBossAnim130D = 0x130d,
  kBossAnimScripts = 0xbe8572, /* per animation: its script */
  kBoss109D = 0x109d,
  kXSpeed = 0x0e89,
  kYSpeed = 0x0ef1,
  kBoss0F25 = 0x0f25,
  kGnawtyHurt = 0x195,
};

static int BossSlot(void) {
  for (int slot = kFirstSlot; slot <= kLastSlot; slot += 2) {
    if (Rd16(kSpriteId + slot) != kBossSprite) continue;
    const uint16_t state = Rd16(kBossState + slot);
    if (state == 5 || state == 6) return slot; /* Very / Really Gnawty */
  }
  return -1;
}

/* Replays one hit someone else landed, when the boss can take it.
 * Returns the memory writes. */
static int BossCatchUp(int slot) {
  const uint16_t left = Rd16(kBossHits + slot);
  if (s.boss_target == kDkc1NetNoBoss || left == 0 || left > 0xff ||
      s.boss_target >= left)
    return 0;
  if (Rd16(kBossAnim + slot) == kGnawtyHurt || Rd16(kBossBlink + slot) ||
      !Rd16(kBossHittable + slot) || Rd16(kBossContact + slot))
    return 0;
  /* B6:DB9B */
  Wr16(kBoss109D + slot, 7);
  Wr16(kBossHittable + slot, 0);
  Wr16(kBossBlink + slot, 0x0f);
  Wr16(kBossContact + slot, 0);
  Wr16(kXSpeed + slot, 0);
  Wr16(kBoss0F25 + slot, 0);
  if (!(Rd16(kYSpeed + slot) & 0x8000)) Wr16(kYSpeed + slot, 0);
  /* BE:80AF with the hurt animation */
  Wr16(kBossAnim + slot, kGnawtyHurt);
  Wr16(kBossAnimSpeed + slot, 0x100);
  Wr16(kBossAnimTimer + slot, 0);
  Wr16(kBossAnim130D + slot, 0);
  Wr16(kBossAnimScript + slot, Rom16(kBossAnimScripts + kGnawtyHurt * 2));
  fprintf(stderr, "[net] shared: boss hit by another player (%u left, others %u)\n",
          left, s.boss_target);
  return 13;
}

/* Shared objects: enemies that can be defeated and items that are taken.
 * Helpers that remove themselves (sprite $6F at a level's start, cameras,
 * spawners), barrels, animal crates and invincible enemies stay local. */
static bool SharedSprite(int id) {
  switch (id) {
  case 0x05: case 0x06: case 0x0e: case 0x19: case 0x1a: case 0x29:
  case 0x2f: case 0x46: case 0x4b: case 0x4d: case 0x4f: case 0x50:
  case 0x53: case 0x54: case 0x55: case 0x56: case 0x68: case 0x78:
    return true; /* Kritter ... Grey Krusha */
  case 0x15: case 0x2c: case 0x34: case 0x42: case 0x45:
  case 0x76:
    return true; /* bananas, balloons, animal tokens (KONG letters stay local) */
  default:
    return false;
  }
}


static uint16_t RoomOf(uint16_t entrance) {
  if (entrance >= kEntranceCount) return 0;
  const uint16_t table = Rom16(0xbd8000u + (uint32_t)entrance * 2u);
  return table >= 0x8000 ? table : 0;
}

static void EnterRoom(uint16_t room) {
  s.room = room;
  s.settle = kSettleFrames;
  s.boss_target = kDkc1NetNoBoss;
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

int Dkc1CoopWorldFrame(bool in_level, uint16_t player_x, uint16_t player_y,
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
  local->boss_hp = kDkc1NetNoBoss;
  memcpy(local->consumed, s.consumed, sizeof local->consumed);
  if (Rd16(kMapLocation)) {
    local->has_progress = 1;
    memcpy(local->progress, &g_ram[kProgress], kDkc1NetProgressSize);
  }
  const int boss = room ? BossSlot() : -1;
  if (boss < 0) return 0;
  const uint16_t left = Rd16(kBossHits + boss);
  if (left <= 0xfe) local->boss_hp = (uint8_t)left;
  return BossCatchUp(boss);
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

/* The world map keeps its own graph in WRAM, built from the progress
 * table only when a file is loaded (B8:97DE); clearing a level adds the
 * paths it opens one by one (BC:B9C6). A level someone else cleared must
 * open its paths the same way, or they would appear only after reloading.
 *   $7EF9FC+node: the node itself (B8:99E4 fills it with its index)
 *   $7EFAFC+node: 1 cleared by Donkey, 2 by Diddy (bit 7 of the progress)
 *   $7EFC00+node*4: up to four neighbours
 * Nodes are places (BC:BAB1). The path list is DATA_B89853: level, from,
 * to, ended by a zero level. The animation queue B8:97DE clears is left
 * alone: the new paths simply exist. */
enum {
  kMapCleared = 0xfafc,
  kMapLinks = 0xfc00,
  kMapPaths = 0xb89853,
};

static bool MapLinkOne(uint8_t from, uint8_t to) {
  const uint32_t at = kMapLinks + (uint32_t)from * 4;
  for (int k = 0; k < 4; k++) {
    const uint8_t v = g_ram[at + k];
    if (v == to) return false;
    if (v == 0) { g_ram[at + k] = to; return true; }
  }
  return false;
}

static int MapOpenLevel(uint8_t level, uint8_t bits) {
  int writes = 0;
  const uint8_t mark = (bits & 0x80) ? 2 : 1;
  if (!(g_ram[kMapCleared + level] & mark)) {
    g_ram[kMapCleared + level] |= mark;
    writes++;
  }
  for (int i = 0; i < 0x100; i++) {
    const uint8_t *e = RomPtr(kMapPaths + (uint32_t)i * 3);
    if (!e || e[0] == 0) break;
    if (e[0] != level) continue;
    const uint8_t from = (uint8_t)Dkc1CoopPlace(e[1]);
    const uint8_t to = (uint8_t)Dkc1CoopPlace(e[2]);
    /* BC:B9C6 links Y->X first and only then X->Y. */
    if (MapLinkOne(from, to)) {
      MapLinkOne(to, from);
      writes += 2;
    }
  }
  return writes;
}

int Dkc1CoopWorldApply(const Dkc1NetWorld *merged, uint16_t player_x,
                       uint16_t player_y) {
  int writes = 0;
  if (merged->has_progress && Rd16(kMapLocation)) {
    int changed = 0;
    for (int i = 0; i < kDkc1NetProgressSize; i++) {
      const uint8_t v = g_ram[kProgress + i];
      const uint8_t m = v | merged->progress[i];
      if (m == v) continue;
      g_ram[kProgress + i] = m;
      writes++;
      changed++;
      if ((m & 1) && !(v & 1)) writes += MapOpenLevel((uint8_t)i, m);
    }
    if (changed) fprintf(stderr, "[net] shared: %d progress bytes from others\n", changed);
  }
  if (!s.room || merged->room != s.room) return writes;
  s.boss_target = merged->boss_hp;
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
