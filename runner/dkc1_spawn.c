/* Spawn a level object for a Lua mod by running the cartridge's own
 * placement sequence.
 *
 * The level object loader places a type-1 record (an enemy or item) like
 * this (BD:FA79-FABB):
 *   JSL BD:F3F3                reserve an actor slot and a sprite VRAM slot -> $86
 *   store x/y, $0B8D = $EC, clear a few fields
 *   LDY initializer / JSL B5:8052   run the B5 template that builds the actor
 * We repeat it with a scratch copy of the CPU, between frames, while the main
 * loop is parked. The only differences: the actor gets no level-record source
 * ($15FD stays $8000, as F3F3 leaves it) and $192B is not touched, so the
 * object scanner never mistakes it for a placed object.
 *
 * Only initializers that the level object lists themselves use are accepted,
 * so a mod cannot point the template interpreter at arbitrary ROM. */
#include "dkc1_spawn.h"

#include "common_rtl.h"
#include "cpu_state.h"
#include "funcs.h"

#include <string.h>

enum {
  kEntranceCount = 0xe6,
  kMaxRecords = 512,
  kMaxInitializers = 1024,
  kSpriteIds = 0x79,
};

static bool s_scanned;
static uint16_t s_known[kMaxInitializers];
static int s_known_count;
static uint16_t s_default[kSpriteIds];   /* most used initializer per sprite */

static uint16_t Rom16(uint32_t addr) {
  const uint8_t *p = RomPtr(addr);
  return p ? (uint16_t)(p[0] | (p[1] << 8)) : 0;
}

/* The sprite id a B5 template writes to $0D45, following $82 includes. */
static int TemplateSprite(uint16_t y, int depth) {
  for (int i = 0; i < 64 && y >= 0x8000 && y < 0xfffc; i++, y += 4) {
    const uint16_t field = Rom16(0xb50000u | y);
    if (field & 0x8000) {
      if ((field >> 8) == 0x82 && depth < 4) {
        const int id = TemplateSprite(Rom16(0xb50000u | (uint16_t)(y + 2)), depth + 1);
        if (id >= 0) return id;
        continue;
      }
      if ((field >> 8) == 0x80) return -1;
      continue; /* other commands take one word, like a field write */
    }
    if (field == 0x0d45) return Rom16(0xb50000u | (uint16_t)(y + 2));
  }
  return -1;
}

static void Scan(void) {
  if (s_scanned || !g_rom) return;
  s_scanned = true;
  static uint16_t counts[kMaxInitializers];
  static int16_t sprite_of[kMaxInitializers];
  memset(counts, 0, sizeof counts);
  for (int e = 0; e < kEntranceCount; e++) {
    const uint16_t table = Rom16(0xbd8000u + (uint32_t)e * 2u);
    if (table < 0x8000) continue;
    for (int r = 0; r < kMaxRecords; r++) {
      const uint16_t rec = (uint16_t)(table + r * 8);
      if (rec < table) break;
      const uint16_t type = Rom16(0xbd0000u | rec);
      if (type == 0 || type > 0x20) break;
      if (type != 1) continue;
      const uint16_t init = Rom16(0xbd0000u | (uint16_t)(rec + 6));
      if (init < 0x8000) continue;
      int k = 0;
      while (k < s_known_count && s_known[k] != init) k++;
      if (k == s_known_count) {
        if (s_known_count == kMaxInitializers) continue;
        s_known[s_known_count++] = init;
        sprite_of[k] = (int16_t)TemplateSprite(init, 0);
      }
      if (counts[k] < 0xffff) counts[k]++;
    }
  }
  uint16_t best[kSpriteIds] = {0};
  for (int k = 0; k < s_known_count; k++) {
    const int id = sprite_of[k];
    if (id <= 0 || id >= kSpriteIds) continue;
    if (counts[k] > best[id]) {
      best[id] = counts[k];
      s_default[id] = s_known[k];
    }
  }
}

uint16_t Dkc1SpawnDefaultInitializer(unsigned sprite) {
  Scan();
  return sprite < kSpriteIds ? s_default[sprite] : 0;
}

int Dkc1SpawnSprites(uint8_t *ids, int max) {
  Scan();
  int n = 0;
  for (int id = 1; id < kSpriteIds && n < max; id++)
    if (s_default[id]) ids[n++] = (uint8_t)id;
  return n;
}

int Dkc1SpawnInitializerSprite(uint16_t initializer) {
  Scan();
  for (int k = 0; k < s_known_count; k++)
    if (s_known[k] == initializer) return TemplateSprite(initializer, 0);
  return -1;
}

static void PrepareCpu(CpuState *scratch, uint8_t bank) {
  *scratch = g_cpu;
  scratch->D = 0;
  scratch->DB = 0x7e;
  scratch->PB = bank;
  scratch->m_flag = 0;
  scratch->x_flag = 0;
  scratch->P = (uint8_t)(scratch->P & ~0x30u);
  scratch->host_return_valid = 0;
}

static void Write16(uint16_t addr, uint16_t value) {
  g_ram[addr] = (uint8_t)value;
  g_ram[addr + 1] = (uint8_t)(value >> 8);
}

int Dkc1SpawnActor(uint16_t initializer, uint16_t x, uint16_t y) {
  if (Dkc1SpawnInitializerSprite(initializer) < 0) return -1;

  CpuState scratch;
  PrepareCpu(&scratch, 0xbd);
  cpu_push_jsl_return_frame(&scratch);
  if (Sprite_SpawnFromTemplate_A_M0X0(&scratch) != RECOMP_RETURN_NORMAL ||
      scratch._flag_C)
    return -1; /* no free actor or sprite VRAM slot */
  const uint16_t slot = (uint16_t)(g_ram[0x86] | (g_ram[0x87] << 8));
  if (slot < 0x02 || slot > 0x32 || (slot & 1)) return -1;

  Write16((uint16_t)(0x0b19 + slot), x);
  Write16((uint16_t)(0x0bc1 + slot), y);
  Write16((uint16_t)(0x0b8d + slot), 0x00ec);
  static const uint16_t kCleared[] = {0x0db9, 0x0e21, 0x1595, 0x11a1,
                                      0x0d11, 0x0ae5, 0x12a5};
  for (size_t i = 0; i < sizeof kCleared / sizeof *kCleared; i++)
    Write16((uint16_t)(kCleared[i] + slot), 0);

  PrepareCpu(&scratch, 0xb5);
  scratch.X = slot;
  scratch.Y = initializer;
  cpu_push_jsl_return_frame(&scratch);
  if (CODE_B58052_M0X0(&scratch) != RECOMP_RETURN_NORMAL) return -1;
  return slot;
}
