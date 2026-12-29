#include "dkc1_game.h"
#include "dkc1_baby_kong.h"
#include "dkc1_video.h"
#include <math.h>
#include "dkc1_terrain.h"
#include "dkc1_wall_seams.h"
#include "dkc1_shadow_window.h"
#include "dkc1_ws_trace.h"
#include "dkc1_game_hooks.h"

#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "cpu_state.h"
#include "snes/dma.h"
#include "snes/cart.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"
#include "snes/saveload.h"
#include "snes/snes.h"
#include "snes/ws_shadow.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  /* DKC1 USA v1.0 vectors: reset $80:8000, native NMI $80:A968 (the runtime's
   * pc24 convention folds the system banks to bank 00). */
  kDkc1ResetPc = 0x008000,
  kDkc1NmiPc = 0x00A968,
};

static bool s_cpu_initialized;
static uint32_t s_resume_pc = kDkc1ResetPc;
static int s_last_lle_result = 1;
static uint64_t s_next_frame_master;

static void Dkc1SetInterpreterA16(CpuState *cpu, uint16_t value) {
  cpu_write_a_m(cpu, value);
  cpu->_flag_Z = value == 0;
  cpu->_flag_N = (value & 0x8000u) != 0;
  cpu->P = (uint8_t)((cpu->P & (uint8_t)~0x82u) |
                     (cpu->_flag_Z ? 0x02u : 0u) |
                     (cpu->_flag_N ? 0x80u : 0u));
}

static void Dkc1InterpreterInitialBackstep(CpuState *cpu, uint32_t pc24) {
  const uint16_t native = (pc24 & 0xffffu) == 0x9ec4u ? 0x0100u : 0x0108u;
  const uint16_t widened = Dkc1VideoInitialBackstep(cpu, native);
  if (widened != native)
    cpu_write_a_m(cpu, (uint16_t)(cpu_read_a16(cpu) -
                                  (uint16_t)(widened - native)));
}

static void Dkc1InterpreterInitialColumnCount(CpuState *cpu,
                                              uint32_t pc24) {
  const uint16_t native = (pc24 & 0xffffu) == 0x9ed6u ? 0x0020u : 0x0021u;
  const uint16_t count = Dkc1VideoInitialColumnCount(cpu, native);
  if (count == native)
    return;
  Dkc1SetInterpreterA16(cpu, count);
  /* Skip the cartridge's LDA #native. The following PHA/loop body remains
   * byte-for-byte cartridge execution; only its initial loop count changes. */
  interp_bridge_pre_opcode_redirect((pc24 + 3u) & 0xffffffu);
}

/* ---- Screen-fixed HUD sprites -------------------------------------------
 * DKC1 draws its HUD (banana counter, lives counter) as ordinary sprites at
 * fixed native positions, sharing OAM with the playfield at varying slots.
 * Attribute every OAM shadow store to the routine that made it, so the
 * widescreen presentation can keep exactly those sprites screen-fixed and
 * anchored to the window edges instead of moving them with the world view.
 * Presentation-only: no cartridge state is read back from this. */
enum {
  kHudOamShadowBase = 0x0200,
  kHudOamShadowBytes = 0x0200,
  kHudDrawGraphics = 0x004c, /* direct page: graphics word being drawn */
  kHudActorFirst = 0x02,
  kHudActorLast = 0x32,
  kHudActorGraphics = 0x0c69,
  kHudActorId = 0x0d45,
  kHudLivesCounterActorId = 0x0069, /* NorSpr69_LivesCounterHUD */
};
static uint8_t s_hud_oam_built[16];
static uint8_t s_hud_oam_latched[16];
/* HUD slots that stay where the game drew them instead of moving to an edge. */
static uint8_t s_hud_oam_center_built[16];
static uint8_t s_hud_oam_center_latched[16];
static uint8_t s_hud_oam_latched_shadow[kHudOamShadowBytes];
/* PPU OAM and HUD classes as last published, for frames without an upload. */
static uint8_t s_hud_oam_published[kHudOamShadowBytes];
static uint8_t s_hud_oam_published_mask[16];
static uint8_t s_hud_oam_published_center[16];
/* Full signed X of each OAM shadow slot, captured when the game stores its
 * low byte. Past 448 columns the 9-bit OAM X cannot say on which side a
 * sprite is; the value the game computed can. */
static int16_t s_oam_full_x_built[128];
static uint8_t s_oam_full_x_built_valid[16];
static int16_t s_oam_full_x_latched[128];
static uint8_t s_oam_full_x_latched_valid[16];

static uint16_t Dkc1HudRead16(uint32_t off) {
  off &= 0x1ffffu;
  return (uint16_t)(g_ram[off] | (g_ram[(off + 1) & 0x1ffffu] << 8));
}

enum { kHudWriterNone, kHudWriterEdge, kHudWriterCenter };

static int Dkc1HudOamWriter(void) {
  extern const char *g_last_recomp_func;
  const char *fn = g_last_recomp_func;
  if (!fn)
    return kHudWriterNone;
  /* $80:A3BD draws the banana counter; $B8:8789 the lives digits. */
  if (!strncmp(fn, "CODE_80A3BD", 11) || !strncmp(fn, "CODE_B88789", 11))
    return kHudWriterEdge;
  /* $80:A503 draws the overlay actors ($34-$72) straight from screen
   * coordinates: collected KONG letters across the top and bananas flying to
   * the counter. They stay where the game put them, centered. */
  if (!strncmp(fn, "CODE_80A503", 11))
    return kHudWriterCenter;
  /* The level loop ($80:9A4E) draws actor $DD, a scenery decoration such as
   * Gang-Plank Galleon's distant island, through $BB:A772 at the fixed
   * screen position $10A0/16 - $100 = 10 instead of at a world position.
   * It belongs to the still sky, not to the terrain, so the world view's
   * offset must not move it. Its draw holds that X base in direct page $90
   * (plus 8 for a second column) and the actor's graphics word in $4C. */
  const uint16_t scenery = Dkc1HudRead16(0x00dd);
  if (scenery && scenery <= kHudActorLast && !strncmp(fn, "CODE_BB", 7)) {
    const int16_t base = (int16_t)Dkc1HudRead16(g_cpu.D + 0x0090);
    if ((base == 10 || base == 18) &&
        Dkc1HudRead16(kHudActorGraphics + scenery) ==
            Dkc1HudRead16(g_cpu.D + kHudDrawGraphics))
      return kHudWriterCenter;
  }
  /* $BB:AAFE is the generic actor draw. It holds the drawn actor's
   * graphics word ($0C69,x) in direct page $4C; the lives counter's DK head
   * is drawn when that word belongs to the lives-counter actor. */
  if (!strncmp(fn, "CODE_BBAAFE", 11)) {
    const uint16_t graphics = Dkc1HudRead16(g_cpu.D + kHudDrawGraphics);
    for (uint32_t actor = kHudActorFirst; actor <= kHudActorLast; actor += 2)
      if (Dkc1HudRead16(kHudActorId + actor) == kHudLivesCounterActorId &&
          Dkc1HudRead16(kHudActorGraphics + actor) == graphics)
        return kHudWriterEdge;
  }
  return kHudWriterNone;
}

/* Slots drawn by the banana renderer (CODE_B8B9B5), for Dkc1GameBananas. */
static uint8_t s_banana_oam_built[16];
static uint8_t s_banana_oam_latched[16];
void (*g_dkc1_line_drawn)(int line);

int Dkc1GameBananas(int *x, int *y, int max) {
  int n = 0;
  for (int slot = 0; slot < 128 && n < max; slot++) {
    if (!(s_banana_oam_latched[slot >> 3] & (1u << (slot & 7)))) continue;
    const uint8_t *oam = g_ram + kHudOamShadowBase + slot * 4;
    if (oam[1] >= 224) continue;
    x[n] = oam[0];
    y[n++] = oam[1];
  }
  return n;
}

static void Dkc1HudOamStore(uint32_t ram_off) {
  const uint32_t slot = (ram_off - kHudOamShadowBase) >> 2;
  if (slot >= 128)
    return;
  /* The object renderers store X with an 8-bit accumulator (M set) whose
   * hidden high byte still holds the high byte of the 16-bit screen X they
   * computed. Word stores (X and Y together) and the off-screen parking pass
   * leave other values there and are rejected by the range check. Sprites
   * placed far past the view are kept too: decoded from 9 bits they would
   * wrap back into the picture. Stores through the WMDATA port ($2180)
   * reach this hook as well. */
  if ((ram_off & 3) == 0) {
    /* The banana renderer (CODE_B8B9B5) tags some X values with bit 15; a
     * value in $8000-$EFFF is that tag over a positive X, not a negative X. */
    const uint16_t a = g_cpu.A;
    const int16_t full =
        (a >= 0x8000 && a < 0xf000) ? (int16_t)(a & 0x7fff) : (int16_t)a;
    const bool known = (g_cpu.P & 0x20) && (g_cpu.A & 0xff) == g_ram[ram_off] &&
                       full >= -4096 && full < 4096;
    s_oam_full_x_built[slot] = full;
    if (known)
      s_oam_full_x_built_valid[slot >> 3] |= (uint8_t)(1u << (slot & 7));
    else
      s_oam_full_x_built_valid[slot >> 3] &= (uint8_t)~(1u << (slot & 7));
  }
  /* Last writer wins: a playfield store reclaims a former HUD slot. */
  const int writer = Dkc1HudOamWriter();
  const uint8_t bit = (uint8_t)(1u << (slot & 7));
  if (g_dkc1_line_drawn) {
    extern const char *g_last_recomp_func;
    if (g_last_recomp_func && !strncmp(g_last_recomp_func, "CODE_B8B9B5", 11))
      s_banana_oam_built[slot >> 3] |= bit;
    else
      s_banana_oam_built[slot >> 3] &= (uint8_t)~bit;
  }
  if (writer != kHudWriterNone)
    s_hud_oam_built[slot >> 3] |= bit;
  else
    s_hud_oam_built[slot >> 3] &= (uint8_t)~bit;
  if (writer == kHudWriterCenter)
    s_hud_oam_center_built[slot >> 3] |= bit;
  else
    s_hud_oam_center_built[slot >> 3] &= (uint8_t)~bit;
}

static void Dkc1HudOamReset(void) {
  memset(s_hud_oam_built, 0, sizeof s_hud_oam_built);
  memset(s_hud_oam_latched, 0, sizeof s_hud_oam_latched);
  memset(s_hud_oam_latched_shadow, 0, sizeof s_hud_oam_latched_shadow);
  memset(s_oam_full_x_built_valid, 0, sizeof s_oam_full_x_built_valid);
  memset(s_oam_full_x_latched_valid, 0, sizeof s_oam_full_x_latched_valid);
  memset(s_hud_oam_center_built, 0, sizeof s_hud_oam_center_built);
  memset(s_hud_oam_center_latched, 0, sizeof s_hud_oam_center_latched);
  memset(s_hud_oam_published_mask, 0, sizeof s_hud_oam_published_mask);
  memset(s_hud_oam_published_center, 0, sizeof s_hud_oam_published_center);
}

/* PPU OAM is the shadow DMA'd at the last NMI, i.e. the shadow latched at the
 * end of the previous draw. Publish a slot as HUD only while its PPU entry
 * still matches that latched shadow entry. */
static void Dkc1HudOamPublish(bool anchor_to_edges) {
  uint8_t mask[16] = {0};
  uint8_t center[16] = {0};
  uint8_t full_x_valid[16] = {0};
  const uint8_t *oam = (const uint8_t *)g_ppu->oam;
  for (int slot = 0; slot < 128; slot++) {
    const uint8_t bit = (uint8_t)(1u << (slot & 7));
    if (memcmp(oam + slot * 4, s_hud_oam_latched_shadow + slot * 4, 4)) {
      /* No new OAM upload reached the PPU (a hit pause, a lag frame): an
       * entry unchanged since the last published frame keeps that frame's
       * class, so a screen-fixed sprite (Galleon's island while K. Rool is
       * hit) does not jump with the world view meanwhile. */
      if (!memcmp(oam + slot * 4, s_hud_oam_published + slot * 4, 4)) {
        mask[slot >> 3] |= s_hud_oam_published_mask[slot >> 3] & bit;
        center[slot >> 3] |= s_hud_oam_published_center[slot >> 3] & bit;
      }
      continue;
    }
    if ((s_hud_oam_latched[slot >> 3] & bit) && anchor_to_edges)
      mask[slot >> 3] |= bit;
    if (s_hud_oam_center_latched[slot >> 3] & bit)
      center[slot >> 3] |= bit;
    if (s_oam_full_x_latched_valid[slot >> 3] & bit)
      full_x_valid[slot >> 3] |= bit;
  }
  memcpy(s_hud_oam_published, oam, sizeof s_hud_oam_published);
  memcpy(s_hud_oam_published_mask, mask, sizeof mask);
  memcpy(s_hud_oam_published_center, center, sizeof center);
  PpuSetWsHudOamMask(g_ppu, mask);
  PpuSetWsHudOamCenterMask(g_ppu, center);
  PpuWsSetOamFullX(g_ppu, s_oam_full_x_latched, full_x_valid);
  /* Whole picture; native x < 128 anchors left, x >= 129 anchors right. */
  PpuSetWsHudOamBand(g_ppu, kDkc1VideoHeight, 128, 129);
  PpuSetWidescreenHudAlwaysVisible(g_ppu, true);
}

static void Dkc1HudOamLatch(void) {
  memcpy(s_banana_oam_latched, s_banana_oam_built, sizeof s_banana_oam_latched);
  memcpy(s_hud_oam_latched, s_hud_oam_built, sizeof s_hud_oam_latched);
  memcpy(s_hud_oam_center_latched, s_hud_oam_center_built,
         sizeof s_hud_oam_center_latched);
  memcpy(s_hud_oam_latched_shadow, g_ram + kHudOamShadowBase,
         sizeof s_hud_oam_latched_shadow);
  memcpy(s_oam_full_x_latched, s_oam_full_x_built,
         sizeof s_oam_full_x_latched);
  memcpy(s_oam_full_x_latched_valid, s_oam_full_x_built_valid,
         sizeof s_oam_full_x_latched_valid);
}

static void Dkc1Initialize(void) {
  Dkc1HudOamReset();
  cpu_set_wram_store_watch(kHudOamShadowBase,
                           kHudOamShadowBase + kHudOamShadowBytes - 1,
                           Dkc1HudOamStore);
#ifdef DKC1_DIXIE_VARIANT
  /* The pinned Dixie image adds pose/layout/graphics data in banks $40-$41.
   * For example pose-table entry $BB:F8A8 points to $41:6000, file $416000.
   * Folding that to $01:6000 reads unrelated tiles as an OAM layout. Keep
   * the existing $C0-$FF stock aliases and enable only the added data banks.
   * This is set before reset and remains host configuration across loads. */
  cart_set_hirom_linear_data_banks(g_snes->cart, true);
#endif
  /* Baby Kong (Kiddy) was removed from the Mods menu and cannot be enabled:
   * its env initializer is intentionally not called, so DKC1_BABY_KONG* has
   * no effect even if set. The compiled hooks remain inert. */
  /* The main engine can reach both initializers while executing through the
   * bank-$00 HiROM interpreter mirror. Generated-C adapters alone therefore
   * miss those entries. Mirror the same two constant substitutions at the
   * exact clean-ROM opcodes; compiled paths continue to use the generated
   * helper calls and never see these hooks. */
  interp_bridge_set_pre_opcode_hook(0x809ec4u,
                                    Dkc1InterpreterInitialBackstep);
  interp_bridge_set_pre_opcode_hook(0x809ed6u,
                                    Dkc1InterpreterInitialColumnCount);
  interp_bridge_set_pre_opcode_hook(0x80c56eu,
                                    Dkc1InterpreterInitialBackstep);
  interp_bridge_set_pre_opcode_hook(0x80c57du,
                                    Dkc1InterpreterInitialColumnCount);
}

typedef struct Dkc1HostSnapshot {
  CpuState cpu;
  uint32_t resume_pc;
  uint64_t next_frame_master;
  uint64_t main_cpu_cycles_estimate;
  uint64_t apu_pace_cycles_estimate;
  uint64_t apu_last_sync_cycles;
  uint64_t apu_last_sync_master;
  int last_lle_result;
  int frame_counter;
  uint8_t cpu_initialized;
  uint8_t last_hdmaen;
  uint8_t memsel;
} Dkc1HostSnapshot;

static void Dkc1SaveWidescreenSnapshot(SaveLoadInfo *sli);
static bool Dkc1LoadWidescreenSnapshot(SaveLoadInfo *sli);
static bool s_ws_snapshot_restore_valid;

enum {
  /* NTSC master clocks per non-short host frame. */
  kDkc1NtscFrameMasterClocks = 1364 * 262,
};

/* Partner celebration.
 *
 * DKC1 plays its victory pose (boss arenas, the giant banana, K. Rool) and
 * its failure pose (Tanked Up Trouble running dry) only on the Kong the
 * player controls: the request in $1E2B is consumed by BF:876C, which runs
 * for the leader alone. BF:FD2B then sets $0579 bit $2000 and the partner's
 * follow code (BF:8AA8) parks itself: Idle animation and state $0C, a bare
 * RTL, so it stands still for the whole scene. This hook makes the partner
 * copy the leader's pose instead.
 *
 * It mirrors what the cartridge does for the leader (BF:87BF/BF:87E2 and
 * BF:FD24): state $11 (BF:9001, which only advances the animation, with no
 * movement or physics), X speed $11A1 cleared, and the animation set the way
 * Player_SetAnimation (BE:80A4) sets it. The fields are written directly
 * rather than by calling BE:80A4, so no cartridge code runs from the host;
 * the partner's own state $11 runs the new script on its next frame. The
 * failure script may move it to $21 (BF:9316, posing on the ground), as it
 * does for the leader.
 *
 * It is stateless: every decision is read from WRAM after the frame, so it
 * is deterministic and survives save states, rewind and replays. It only
 * engages a partner that is present ($0579 bit 0) and standing, walking or
 * running, either in its follow states ($02/$05) or parked by BF:8AA8 ($0C
 * with $0579 bit $2000 set). If the leader leaves the pose (K. Rool's false
 * ending), the partner returns to follow state $02, whose own code parks it
 * again while bit $2000 is still set.
 *
 * The scripts do more than pose. Donkey's and Diddy's both start the victory
 * music (BE:8917), and at the end both call BE:8B31, which ENDS THE SCENE
 * unless the Kong is in state $55. Only the leader may do that. A partner
 * that did it too ended a bonus room twice (the second time $0565, the way
 * back, was already cleared, and entrance 0 is Jungle Hijinxs), and ended
 * K. Rool's false defeat, which the game keeps open with that very state $55:
 * no fake credits and no last phase. So the partner's script skips the music
 * and stops on its last picture before BE:8B31.
 *
 * Off by default: in the cartridge the partner stands still.
 * DKC1_PARTNER_CELEBRATION=1 turns it on; otherwise the desktop setting
 * (Dkc1SetPartnerCelebration) decides. */
static int s_partner_celebration = -1; /* -1: not decided yet */

void Dkc1SetPartnerCelebration(bool enabled) {
  const char *env = getenv("DKC1_PARTNER_CELEBRATION");
  s_partner_celebration = env && *env ? env[0] != '0' : enabled;
}

#ifndef DKC1_DIXIE_VARIANT
enum {
  kKongSlotDonkey = 0x02,           /* Kong actors are fixed: $84 = slot-2 */
  kKongSlotDiddy = 0x04,
  kKongDiddyAnimOffset = 0x68,      /* BE:80A4 adds Diddy_Idle-1 */
  kKongAnimIdle = 0x01,
  kKongAnimRun = 0x02,
  kKongAnimWalk = 0x03,
  kKongAnimVictory = 0x63,
  kKongAnimFailure = 0x64,
  kKongStateFollow = 0x02,
  kKongStateFollowIdle = 0x05,
  kKongStateParked = 0x0c,          /* BF:8FB9, a bare RTL */
  kKongStatePoseHold = 0x11,
  kKongStatePoseStand = 0x21,       /* BF:9316, set by the failure script */
  kKongStateKRoolVictory = 0x55,
};

static uint16_t PartnerWram16(uint32_t address) {
  return (uint16_t)(g_ram[address] | (g_ram[address + 1] << 8));
}

static void PartnerWriteWram16(uint32_t address, uint16_t value) {
  g_ram[address] = (uint8_t)value;
  g_ram[address + 1] = (uint8_t)(value >> 8);
}

/* Semantic (Donkey-numbered) animation of a Kong actor. */
static uint16_t PartnerKongAnim(uint32_t slot) {
  const uint16_t anim = PartnerWram16(0x10d1 + slot);
  if (slot != kKongSlotDiddy) return anim;
  return anim > kKongDiddyAnimOffset ? (uint16_t)(anim - kKongDiddyAnimOffset)
                                     : 0;
}

/* Player_SetAnimation (BE:80A4) minus its first script step, which the
 * actor's own state handler then runs through BE:80E1 on the next frame. */
static bool PartnerSetAnimation(uint32_t slot, uint16_t semantic) {
  const uint16_t anim = slot == kKongSlotDiddy
      ? (uint16_t)(semantic + kKongDiddyAnimOffset) : semantic;
  const uint8_t *script = RomPtr(0xbe8572 + (uint32_t)anim * 2);
  if (!script) return false;
  const uint16_t script_index = (uint16_t)(script[0] | (script[1] << 8));
  if (script_index == 0) return false;
  PartnerWriteWram16(0x16ad + (slot - kKongSlotDonkey), semantic);
  PartnerWriteWram16(0x10d1 + slot, anim);
  PartnerWriteWram16(0x1139 + slot, 0x0100);  /* AnimationSpeed */
  PartnerWriteWram16(0x1105 + slot, 0);       /* DisplayCurrentPoseTimer */
  PartnerWriteWram16(0x130d + slot, 0);
  PartnerWriteWram16(0x116d + slot, script_index);
  return true;
}

/* Keeps a posing partner away from the calls in its script that belong to the
 * leader. After a frame $116D points at the command that runs when the current
 * picture's time is up; $81 is a call, with its 24-bit address. */
static void PartnerGuardScript(uint32_t slot) {
  const uint16_t at = PartnerWram16(0x116d + slot);
  const uint8_t *next = RomPtr(0xbe0000 + at);
  if (at < 0x8000 || at > 0xfffc || !next || next[0] != 0x81 || next[3] != 0xbe)
    return;
  switch (next[1] | (next[2] << 8)) {
    case 0x8917:                                  /* victory music */
    case 0x8b73:                                  /* failure music */
      PartnerWriteWram16(0x116d + slot, (uint16_t)(at + 4));
      break;
    case 0x8b31:                                  /* ends the scene */
    case 0x8b0a:                                  /* the leader's way out of $55 */
      PartnerWriteWram16(0x1105 + slot, 0x4000);  /* hold this picture */
      break;
  }
}

static void Dkc1PartnerCelebration(void) {
  if (s_partner_celebration < 0) {
    const char *env = getenv("DKC1_PARTNER_CELEBRATION");
    s_partner_celebration = env && *env && env[0] != '0';
  }
  if (!s_partner_celebration || g_ram[0x00d5] == 0) return;           /* not in a level */
  if ((PartnerWram16(0x0579) & 1) == 0) return;          /* one Kong only */
  if (PartnerWram16(0x0d45 + kKongSlotDonkey) != 1 ||
      PartnerWram16(0x0d45 + kKongSlotDiddy) != 2)
    return;
  const uint16_t leader_kong = PartnerWram16(0x056f);
  if (leader_kong != 1 && leader_kong != 2) return;
  const uint32_t leader = leader_kong == 1 ? kKongSlotDonkey : kKongSlotDiddy;
  const uint32_t partner = leader == kKongSlotDonkey ? kKongSlotDiddy
                                                     : kKongSlotDonkey;

  const uint16_t leader_state = PartnerWram16(0x1029 + leader);
  const uint16_t leader_anim = PartnerKongAnim(leader);
  const bool posing =
      (leader_state == kKongStatePoseHold ||
       leader_state == kKongStatePoseStand ||
       leader_state == kKongStateKRoolVictory) &&
      (leader_anim == kKongAnimVictory || leader_anim == kKongAnimFailure);
  const uint16_t partner_state = PartnerWram16(0x1029 + partner);
  const uint16_t partner_anim = PartnerKongAnim(partner);

  if (posing) {
    if (partner_state == kKongStatePoseHold || partner_state == kKongStatePoseStand) {
      if (partner_anim == leader_anim) PartnerGuardScript(partner);
      return;
    }
    const bool parked_by_game = partner_state == kKongStateParked &&
                                (PartnerWram16(0x0579) & 0x2000) != 0;
    if (partner_state != kKongStateFollow &&
        partner_state != kKongStateFollowIdle && !parked_by_game)
      return;
    if (partner_anim != kKongAnimIdle && partner_anim != kKongAnimRun &&
        partner_anim != kKongAnimWalk)
      return;  /* airborne, landing, turning...: try again next frame */
    if (!PartnerSetAnimation(partner, leader_anim)) return;
    PartnerWriteWram16(0x1029 + partner, kKongStatePoseHold);
    PartnerWriteWram16(0x11a1 + partner, 0);
    return;
  }
  /* The leader is no longer posing: release a partner this hook posed. */
  if ((partner_state == kKongStatePoseHold ||
       partner_state == kKongStatePoseStand) &&
      (partner_anim == kKongAnimVictory || partner_anim == kKongAnimFailure) &&
      PartnerSetAnimation(partner, kKongAnimIdle))
    PartnerWriteWram16(0x1029 + partner, kKongStateFollow);
}
#endif

static void Dkc1RunOneFrame(void) {
  bool first_frame = !s_cpu_initialized;
  /* This must precede the cartridge scanner/allocation pass. It records free
   * actor slots left by the completed prior frame so same-ID/source reuse is
   * recognized as a new placed-object generation. */
  Dkc1VideoObserveActorPool(g_ram);
  if (s_next_frame_master == 0) {
    s_next_frame_master =
        g_cpu.master_cycles + kDkc1NtscFrameMasterClocks;
  }
  while (s_next_frame_master <= g_cpu.master_cycles)
    s_next_frame_master += kDkc1NtscFrameMasterClocks;
  interp_bridge_set_master_deadline(s_next_frame_master);

  if (first_frame) {
    cpu_state_init(&g_cpu, g_ram);
    s_cpu_initialized = true;
  }
  if (!first_frame && g_snes->nmiEnabled) {
    /* Rare's engine parks the main loop at WAI; the NMI performs the frame's
     * VBlank work. Push the interrupt frame at the parked PC and run handler
     * plus continuation to the next quiescent wait (works for both an RTI
     * handler and a DKC2-style non-returning frame dispatcher). */
    g_snes->inNmi = true;
    cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
    s_last_lle_result =
        interp_bridge_run_until_quiescent(&g_cpu, kDkc1NmiPc);
  } else {
    s_last_lle_result =
        interp_bridge_run_until_quiescent(&g_cpu, s_resume_pc);
  }

  Dkc1BabyKongApplyMoves(g_ram);

  interp_bridge_set_master_deadline(0);
  s_resume_pc = interp_bridge_lle_resume_pc();
  if (g_cpu.master_cycles < s_next_frame_master) {
    g_cpu.master_cycles = s_next_frame_master;
    snes_sync_master_clock(g_snes, g_cpu.master_cycles);
  }
  s_next_frame_master += kDkc1NtscFrameMasterClocks;
#ifndef DKC1_DIXIE_VARIANT
  Dkc1PartnerCelebration();
#endif
}

static void Dkc1SaveExtra(SaveLoadInfo *sli) {
  Dkc1HostSnapshot snapshot;
  memset(&snapshot, 0, sizeof snapshot);
  snapshot.cpu = g_cpu;
  snapshot.cpu.ram = NULL;
  snapshot.resume_pc = s_resume_pc;
  snapshot.next_frame_master = s_next_frame_master;
  snapshot.main_cpu_cycles_estimate = g_main_cpu_cycles_estimate;
  snapshot.apu_pace_cycles_estimate = g_apu_pace_cycles_estimate;
  snapshot.apu_last_sync_cycles = g_apu_last_sync_cycles;
  snapshot.apu_last_sync_master = g_apu_last_sync_master;
  snapshot.last_lle_result = s_last_lle_result;
  snapshot.frame_counter = snes_frame_counter;
  snapshot.cpu_initialized = s_cpu_initialized ? 1u : 0u;
  snapshot.last_hdmaen = g_snesrecomp_last_hdmaen;
  snapshot.memsel = g_memsel;
  sli->func(sli, &snapshot, sizeof snapshot);
  Dkc1SaveWidescreenSnapshot(sli);
}

static void Dkc1LoadExtra(SaveLoadInfo *sli, uint32_t version) {
  Dkc1HostSnapshot snapshot;
  sli->func(sli, &snapshot, sizeof snapshot);
  g_cpu = snapshot.cpu;
  g_cpu.ram = g_ram;
  s_resume_pc = snapshot.resume_pc;
  s_next_frame_master = snapshot.next_frame_master;
  g_main_cpu_cycles_estimate = snapshot.main_cpu_cycles_estimate;
  g_apu_pace_cycles_estimate = snapshot.apu_pace_cycles_estimate;
  g_apu_last_sync_cycles = snapshot.apu_last_sync_cycles;
  g_apu_last_sync_master = snapshot.apu_last_sync_master;
  s_last_lle_result = snapshot.last_lle_result;
  snes_frame_counter = snapshot.frame_counter;
  s_cpu_initialized = snapshot.cpu_initialized != 0;
  g_snesrecomp_last_hdmaen = snapshot.last_hdmaen;
  g_memsel = snapshot.memsel;
  s_ws_snapshot_restore_valid =
      version >= 8 && Dkc1LoadWidescreenSnapshot(sli);
}

static void Dkc1ResetWidescreenShadow(void);

static void Dkc1OnStateLoaded(uint32_t version) {
  g_cpu.ram = g_ram;
  Dkc1HudOamReset();
  g_apu_last_sync_master = g_cpu.master_cycles;
  g_snes->beamMasterLast = g_cpu.master_cycles;
  interp_bridge_set_master_deadline(0);
  /* RTLS v4-v8 omitted VMAIN and the other PPU write-port latches.  Every DKC
   * frame-boundary path restores VMAIN to $80 after temporary $00/$81 tilemap
   * transfers.  Re-establish that cartridge invariant for existing playtester
   * states; v9+ restores the exact serialized value instead. */
  if (version < 9) {
    g_snes->ppu->vramIncrementOnHigh = true;
    g_snes->ppu->vramRemapMode = 0;
    g_snes->ppu->vramIncrement = 1;
  }
  const bool restored_host_widescreen = s_ws_snapshot_restore_valid;
  const char *cold_load = getenv("DKC1_WS_COLD_STATE_LOAD");
  const bool force_cold_widescreen =
      cold_load && *cold_load && *cold_load != '0';
  /* Diagnostic oracle: keep the loaded SNES machine state byte-exact while
   * deliberately discarding only the serialized host presentation history.
   * This makes retained-margin contamination directly comparable against a
   * cold reconstruction from the same v8 snapshot. It is default-off and
   * never changes ordinary quickload semantics. */
  if (!restored_host_widescreen || force_cold_widescreen) {
    Dkc1ResetWidescreenShadow();
    Dkc1VideoResetPlacedActorPhases();
  }
  s_ws_snapshot_restore_valid = false;
}

static const RtlGameInfo kDkc1GameInfo = {
  .title = "dkc1",
  .initialize = &Dkc1Initialize,
  .run_frame = &Dkc1RunOneFrame,
  .draw_ppu_frame = &Dkc1DrawPpuFrame,
  .save_name_prefix = "dkc1s",
  .state_save_extra = &Dkc1SaveExtra,
  .state_load_extra = &Dkc1LoadExtra,
  .on_state_loaded = &Dkc1OnStateLoaded,
};

const RtlGameInfo *Dkc1GameInfo(void) {
  return &kDkc1GameInfo;
}

/* Environment switches read every frame. They are set before the first frame
 * (the desktop settings that write them require a restart), and getenv walks
 * the whole environment on each call, so each name is looked up once. */
static const char *Dkc1FrameEnv(const char *name) {
  static struct { const char *name; const char *value; } cache[24];
  static int count;
  for (int i = 0; i < count; i++)
    if (cache[i].name == name || !strcmp(cache[i].name, name))
      return cache[i].value;
  const char *value = getenv(name);
  if (count < (int)(sizeof cache / sizeof cache[0])) {
    cache[count].name = name;
    cache[count].value = value;
    count++;
  }
  return value;
}

void Dkc1BeginDrawing(uint8_t *pixels, size_t pitch) {
  /* The SNES fetches at most 32 sprites / 34 slivers per line and drops the
   * rest, which makes crowded lines flicker or lose sprites. The recomp has no
   * such limit, so it is off unless DKC1_SPRITE_LIMITS=1 asks for the
   * authentic behaviour (with the widescreen budget on top of it). */
  const char *limits = Dkc1FrameEnv("DKC1_SPRITE_LIMITS");
  const bool authentic_limits = limits && limits[0] == '1';
  PpuBeginDrawing(g_ppu, pixels, pitch,
                  kPpuRenderFlags_NewRenderer |
                      (authentic_limits
                           ? kPpuRenderFlags_WidescreenSpriteBudget
                           : kPpuRenderFlags_NoSpriteLimits));
  const char *provenance = Dkc1FrameEnv("DKC1_WS_PROVENANCE");
  WsShadowDebugSetProvenanceEnabled(
      provenance && *provenance && *provenance != '0');
}

void Dkc1DebugSetLayerMask(uint8_t mask) {
  g_snes_ppu_dbg_layer_mask = mask;
}

uint8_t Dkc1DebugLayerMask(void) {
  return g_snes_ppu_dbg_layer_mask;
}

void Dkc1DebugSetProvenanceOverlay(int enabled) {
  WsShadowDebugSetProvenanceEnabled(enabled != 0);
}

int Dkc1DebugProvenanceOverlay(void) {
  return WsShadowDebugProvenanceEnabled() ? 1 : 0;
}

/* ---- SuperZSNES v0.230 portable-state bridge --------------------------
 *
 * BinaryFormatter is kept out of the native runtime.  The companion exporter
 * turns the source state into exact-size raw memories plus small scalar JSON
 * objects.  This reader accepts only the exporter format, only a frame-boundary
 * state with inactive general DMA, and only a PC present in the recomp dispatch
 * table.  A rejected bundle never silently falls back to a partial import. */

static int Dkc1ExternalError(char *error, size_t size, const char *message) {
  if (error && size) snprintf(error, size, "%s", message ? message : "error");
  return 0;
}

static int Dkc1ReadExternalFile(const char *directory, const char *name,
                                uint8_t *data, size_t size) {
  char path[1024];
  if (!directory || !name ||
      snprintf(path, sizeof path, "%s\\%s", directory, name) < 0)
    return 0;
  FILE *stream = fopen(path, "rb");
  if (!stream) return 0;
  int ok = fread(data, 1, size, stream) == size && fgetc(stream) == EOF;
  fclose(stream);
  return ok;
}

static char *Dkc1ReadExternalText(const char *directory, const char *name,
                                  size_t maximum) {
  char path[1024];
  if (!directory || !name ||
      snprintf(path, sizeof path, "%s\\%s", directory, name) < 0)
    return NULL;
  FILE *stream = fopen(path, "rb");
  if (!stream) return NULL;
  if (fseek(stream, 0, SEEK_END) != 0) { fclose(stream); return NULL; }
  long length = ftell(stream);
  if (length < 0 || (size_t)length > maximum ||
      fseek(stream, 0, SEEK_SET) != 0) {
    fclose(stream);
    return NULL;
  }
  char *text = (char *)malloc((size_t)length + 1);
  if (!text) { fclose(stream); return NULL; }
  int ok = fread(text, 1, (size_t)length, stream) == (size_t)length &&
           fgetc(stream) == EOF;
  fclose(stream);
  if (!ok) { free(text); return NULL; }
  text[length] = '\0';
  return text;
}

static int Dkc1JsonI64(const char *json, const char *field, int64_t *value) {
  char pattern[128];
  if (!json || !field || !value ||
      snprintf(pattern, sizeof pattern, "\"%s\":", field) < 0)
    return 0;
  const char *at = strstr(json, pattern);
  if (!at || strstr(at + strlen(pattern), pattern)) return 0;
  at += strlen(pattern);
  char *end = NULL;
  long long parsed = strtoll(at, &end, 10);
  if (end == at || (*end != ',' && *end != '}')) return 0;
  *value = (int64_t)parsed;
  return 1;
}

static int Dkc1JsonBool(const char *json, const char *field, int *value) {
  char pattern[128];
  if (!json || !field || !value ||
      snprintf(pattern, sizeof pattern, "\"%s\":", field) < 0)
    return 0;
  const char *at = strstr(json, pattern);
  if (!at || strstr(at + strlen(pattern), pattern)) return 0;
  at += strlen(pattern);
  if (!strncmp(at, "true", 4)) { *value = 1; return 1; }
  if (!strncmp(at, "false", 5)) { *value = 0; return 1; }
  return 0;
}

static int Dkc1JsonByteArray(const char *json, const char *field,
                             uint8_t *values, size_t count) {
  char pattern[128];
  if (!json || !field || !values ||
      snprintf(pattern, sizeof pattern, "\"%s\":[", field) < 0)
    return 0;
  const char *at = strstr(json, pattern);
  if (!at || strstr(at + strlen(pattern), pattern)) return 0;
  at += strlen(pattern);
  for (size_t i = 0; i < count; i++) {
    char *end = NULL;
    unsigned long parsed = strtoul(at, &end, 10);
    if (end == at || parsed > 255) return 0;
    values[i] = (uint8_t)parsed;
    if (i + 1 < count) {
      if (*end != ',') return 0;
      at = end + 1;
    } else if (*end != ']') {
      return 0;
    }
  }
  return 1;
}

static uint16_t Dkc1ExternalLe16(const uint8_t *p) {
  return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int Dkc1ExternalGetI64(const char *json, const char *field,
                              int64_t *value, char *error, size_t size) {
  if (Dkc1JsonI64(json, field, value)) return 1;
  char message[256];
  snprintf(message, sizeof message, "missing or ambiguous JSON integer: %s",
           field);
  return Dkc1ExternalError(error, size, message);
}

static uint8_t Dkc1ExternalCpuFlags(const char *cpu_json, int *ok) {
  static const char *names[8] = {
    "flagC", "flagZ", "flagI", "flagD", "flagX", "flagM", "flagV", "flagN"
  };
  uint8_t p = 0;
  *ok = 1;
  for (int bit = 0; bit < 8; bit++) {
    int value = 0;
    if (!Dkc1JsonBool(cpu_json, names[bit], &value)) { *ok = 0; return 0; }
    if (value) p |= (uint8_t)(1u << bit);
  }
  return p;
}

static int Dkc1ApplyExternalPpu(const uint8_t *io, const uint8_t *cgram,
                                const uint8_t *oam, const uint8_t *vram,
                                const char *ppu_json, int frame,
                                char *error, size_t error_size) {
  Ppu *ppu = g_snes->ppu;
  int64_t value = 0;
  int64_t dma_active = 0;
  if (!Dkc1ExternalGetI64(ppu_json, "_dmaActive", &dma_active,
                          error, error_size)) return 0;
  if (dma_active != 0)
    return Dkc1ExternalError(error, error_size,
                             "active general DMA is not importable safely");

  ppu_reset(ppu);
  ppu->inidisp = io[0x100];
  ppu->obsel = io[0x101];
  ppu->oamaddl = io[0x102];
  ppu->oamaddh = io[0x103];
  ppu->bgmode = io[0x105];
  ppu->mosaic = io[0x106];
  memcpy(ppu->bgXsc, io + 0x107, 4);
  ppu->bgTileAdr = Dkc1ExternalLe16(io + 0x10b);
  ppu->m7sel = io[0x11a];
  ppu->setini = io[0x133];
  ppu->windowsel = (uint32_t)io[0x123] |
                   ((uint32_t)io[0x124] << 8) |
                   ((uint32_t)io[0x125] << 16);
  ppu->window1left = io[0x126];
  ppu->window1right = io[0x127];
  ppu->window2left = io[0x128];
  ppu->window2right = io[0x129];
  ppu->wbgobjlog = Dkc1ExternalLe16(io + 0x12a);
  ppu->screenEnabled[0] = io[0x12c];
  ppu->screenEnabled[1] = io[0x12d];
  ppu->screenWindowed[0] = io[0x12e];
  ppu->screenWindowed[1] = io[0x12f];
  ppu->cgwsel = io[0x130];
  ppu->cgadsub = io[0x131];

#define DKC1_IMPORT_PPU_I64(name, target)                                    \
  do {                                                                        \
    if (!Dkc1ExternalGetI64(ppu_json, name, &value, error, error_size))       \
      return 0;                                                               \
    target = value;                                                           \
  } while (0)
  DKC1_IMPORT_PPU_I64("_scroll1X", ppu->hScroll[0]);
  DKC1_IMPORT_PPU_I64("_scroll1Y", ppu->vScroll[0]);
  DKC1_IMPORT_PPU_I64("_scroll2X", ppu->hScroll[1]);
  DKC1_IMPORT_PPU_I64("_scroll2Y", ppu->vScroll[1]);
  DKC1_IMPORT_PPU_I64("_scroll3X", ppu->hScroll[2]);
  DKC1_IMPORT_PPU_I64("_scroll3Y", ppu->vScroll[2]);
  DKC1_IMPORT_PPU_I64("_scroll4X", ppu->hScroll[3]);
  DKC1_IMPORT_PPU_I64("_scroll4Y", ppu->vScroll[3]);
  DKC1_IMPORT_PPU_I64("_m7A", ppu->m7matrix[0]);
  DKC1_IMPORT_PPU_I64("_m7B", ppu->m7matrix[1]);
  DKC1_IMPORT_PPU_I64("_m7C", ppu->m7matrix[2]);
  DKC1_IMPORT_PPU_I64("_m7D", ppu->m7matrix[3]);
  DKC1_IMPORT_PPU_I64("_m7X", ppu->m7matrix[4]);
  DKC1_IMPORT_PPU_I64("_m7Y", ppu->m7matrix[5]);
  DKC1_IMPORT_PPU_I64("_fixedColor", ppu->fixedColor);
  DKC1_IMPORT_PPU_I64("_vramReadLatch", ppu->vramReadBuffer);
  DKC1_IMPORT_PPU_I64("_ophct", ppu->hCount);
  DKC1_IMPORT_PPU_I64("_opvct", ppu->vCount);
  DKC1_IMPORT_PPU_I64("_bgofs_latch", ppu->scrollPrev);
  DKC1_IMPORT_PPU_I64("_bghofs_latch", ppu->scrollPrev2);
#undef DKC1_IMPORT_PPU_I64

  ppu->vramPointer = Dkc1ExternalLe16(io + 0x116);
  ppu->vramIncrementOnHigh = (io[0x115] & 0x80) != 0;
  ppu->vramRemapMode = (io[0x115] >> 2) & 3;
  ppu->vramIncrement = (io[0x115] & 3) == 0 ? 1 :
                       (io[0x115] & 3) == 1 ? 32 : 128;
  ppu->cgramPointer = io[0x121];
  ppu->cgramSecondWrite = false;
  ppu->oamAdr = ppu->oamaddl;
  ppu->oamInHigh = (ppu->oamaddh & 1) != 0;
  ppu->oamSecondWrite = false;
  ppu->m7prev = ppu->scrollPrev;
  ppu->evenFrame = (frame & 1) == 0;
  ppu->frameOverscan = (ppu->setini & 4) != 0;
  ppu->frameInterlace = (ppu->setini & 1) != 0;
  memcpy(ppu->cgram, cgram, 512);
  memcpy(ppu->oam, oam, 512);
  memcpy(ppu->highOam, oam + 512, 32);
  memcpy(ppu->vram, vram, 65536);
  return 1;
}

static int Dkc1ApplyExternalApu(const uint8_t *spc_ram,
                                const char *cpu_json,
                                const char *spc_json,
                                const char *dsp_json,
                                char *error, size_t error_size) {
  Apu *apu = g_snes->apu;
  int64_t value = 0;
  memcpy(apu->ram, spc_ram, 65536);

#define DKC1_IMPORT_SPC_I64(name, target)                                    \
  do {                                                                        \
    if (!Dkc1ExternalGetI64(spc_json, name, &value, error, error_size))       \
      return 0;                                                               \
    target = value;                                                           \
  } while (0)
  DKC1_IMPORT_SPC_I64("regA", apu->spc->a);
  DKC1_IMPORT_SPC_I64("regX", apu->spc->x);
  DKC1_IMPORT_SPC_I64("regY", apu->spc->y);
  DKC1_IMPORT_SPC_I64("regS", apu->spc->sp);
  DKC1_IMPORT_SPC_I64("regPC", apu->spc->pc);
  DKC1_IMPORT_SPC_I64("dspRegister", apu->dspAdr);
  DKC1_IMPORT_SPC_I64("spc700TotalCycleCounter", value);
  uint64_t spc_cycles = (uint64_t)value;
  int64_t control = 0;
  DKC1_IMPORT_SPC_I64("controlPort", control);
  apu->romReadable = (control & 0x80) != 0;
  for (int i = 0; i < 3; i++) {
    char target_name[32], divider_name[32], counter_name[32];
    snprintf(target_name, sizeof target_name, "timer%dtarget", i);
    snprintf(divider_name, sizeof divider_name, "timer%dstage2", i);
    snprintf(counter_name, sizeof counter_name, "timer%dstage3", i);
    DKC1_IMPORT_SPC_I64(target_name, value);
    apu->timer[i].target = value == 256 ? 0 : (uint8_t)value;
    DKC1_IMPORT_SPC_I64(divider_name, value);
    apu->timer[i].divider = (uint8_t)value;
    DKC1_IMPORT_SPC_I64(counter_name, value);
    apu->timer[i].counter = (uint8_t)value & 0x0f;
    apu->timer[i].enabled = (control & (1 << i)) != 0;
    apu->timer[i].cycles = (uint8_t)((i == 2 ? 15 : 127) -
        (spc_cycles & (uint64_t)(i == 2 ? 15 : 127)));
  }
#undef DKC1_IMPORT_SPC_I64

  static const char *spc_flags[8] = {
    "flagC", "flagZ", "flagI", "flagH", "flagB", "flagP", "flagV", "flagN"
  };
  bool *spc_targets[8] = {
    &apu->spc->c, &apu->spc->z, &apu->spc->i, &apu->spc->h,
    &apu->spc->b, &apu->spc->p, &apu->spc->v, &apu->spc->n
  };
  for (int i = 0; i < 8; i++) {
    int flag = 0;
    if (!Dkc1JsonBool(spc_json, spc_flags[i], &flag))
      return Dkc1ExternalError(error, error_size, "missing SPC flag");
    *spc_targets[i] = flag != 0;
  }
  apu->spc->stopped = false;
  apu->cpuCyclesLeft = 0;
  apu->cycles = (uint32_t)spc_cycles;
  apu->portClock = spc_cycles;
  apu_clearPortQueue(apu);

  static const char *in_names[4] = {
    "spcPort2140", "spcPort2141", "spcPort2142", "spcPort2143"
  };
  static const char *out_names[4] = {
    "spcPortf4", "spcPortf5", "spcPortf6", "spcPortf7"
  };
  for (int i = 0; i < 4; i++) {
    if (!Dkc1ExternalGetI64(cpu_json, in_names[i], &value, error, error_size))
      return 0;
    apu->inPorts[i] = (uint8_t)value;
    if (!Dkc1ExternalGetI64(cpu_json, out_names[i], &value, error, error_size))
      return 0;
    apu->outPorts[i] = (uint8_t)value;
  }

  uint8_t dsp_values[128];
  if (!Dkc1JsonByteArray(dsp_json, "dspValues", dsp_values,
                         sizeof dsp_values))
    return Dkc1ExternalError(error, error_size,
                             "invalid DSP register array");
  dsp_reset(apu->dsp);
  for (int i = 0; i < 128; i++) dsp_write(apu->dsp, (uint8_t)i, dsp_values[i]);
  return 1;
}

int Dkc1ImportSuperZsnesState(const char *directory,
                              char *error, size_t error_size) {
  enum { kIoSize = 16384, kWramSize = 131072 };
  uint8_t *wram = (uint8_t *)malloc(kWramSize);
  uint8_t *spc = (uint8_t *)malloc(65536);
  uint8_t *vram = (uint8_t *)malloc(65536);
  uint8_t *io = (uint8_t *)malloc(kIoSize);
  uint8_t cgram[512], oam[544];
  char *manifest = NULL, *master = NULL, *cpu = NULL, *spc_json = NULL;
  char *ppu = NULL, *dsp = NULL;
  int ok = 0;
  if (!wram || !spc || !vram || !io) {
    Dkc1ExternalError(error, error_size, "out of memory importing state");
    goto done;
  }
  manifest = Dkc1ReadExternalText(directory, "manifest.json", 65536);
  master = Dkc1ReadExternalText(directory, "master.json", 65536);
  cpu = Dkc1ReadExternalText(directory, "cpu65816.json", 65536);
  spc_json = Dkc1ReadExternalText(directory, "spc700.json", 65536);
  ppu = Dkc1ReadExternalText(directory, "ppu.json", 65536);
  dsp = Dkc1ReadExternalText(directory, "dsp.json", 1024 * 1024);
  if (!manifest || !master || !cpu || !spc_json || !ppu || !dsp ||
      !strstr(manifest, "\"format\":\"superzsnes-v0230-portable-state\"") ||
      !strstr(manifest, "\"version\":1") ||
      !Dkc1ReadExternalFile(directory, "wram.bin", wram, kWramSize) ||
      !Dkc1ReadExternalFile(directory, "spc-ram.bin", spc, 65536) ||
      !Dkc1ReadExternalFile(directory, "vram.bin", vram, 65536) ||
      !Dkc1ReadExternalFile(directory, "io-registers.bin", io, kIoSize) ||
      !Dkc1ReadExternalFile(directory, "cgram.bin", cgram, sizeof cgram) ||
      !Dkc1ReadExternalFile(directory, "oam.bin", oam, sizeof oam)) {
    Dkc1ExternalError(error, error_size,
                      "bundle is incomplete or has the wrong format");
    goto done;
  }

  int64_t frame = 0, reg_a = 0, reg_x = 0, reg_y = 0, reg_s = 0;
  int64_t reg_d = 0, reg_db = 0, reg_pb = 0, reg_pc = 0, total_cycles = 0;
  if (!Dkc1ExternalGetI64(master, "_curFrameNo", &frame, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regA", &reg_a, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regX", &reg_x, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regY", &reg_y, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regS", &reg_s, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regD", &reg_d, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regDB", &reg_db, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regPB", &reg_pb, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "regPC", &reg_pc, error, error_size) ||
      !Dkc1ExternalGetI64(cpu, "totalCycles", &total_cycles,
                          error, error_size)) goto done;
  if (frame < 0 || reg_pc < 0 || reg_pc > 0xffff || total_cycles < 0) {
    Dkc1ExternalError(error, error_size, "state contains invalid execution values");
    goto done;
  }
  int flag_ok = 0;
  uint8_t p = Dkc1ExternalCpuFlags(cpu, &flag_ok);
  int e_flag = 0;
  if (!flag_ok || !Dkc1JsonBool(cpu, "flagE", &e_flag)) {
    Dkc1ExternalError(error, error_size, "state contains invalid CPU flags");
    goto done;
  }
  uint32_t pc24 = (((uint32_t)reg_pb >> 16) & 0x7fu) << 16 |
                  (uint16_t)reg_pc;

  memcpy(g_ram, wram, kWramSize);
  memset(&g_cpu, 0, sizeof g_cpu);
  g_cpu.A = (uint16_t)reg_a;
  g_cpu.X = (uint16_t)reg_x;
  g_cpu.Y = (uint16_t)reg_y;
  g_cpu.S = (uint16_t)reg_s;
  g_cpu.D = (uint16_t)reg_d;
  g_cpu.DB = (uint8_t)(reg_db >> 16);
  g_cpu.PB = (uint8_t)(reg_pb >> 16);
  g_cpu.P = p;
  g_cpu.m_flag = (p >> 5) & 1;
  g_cpu.x_flag = (p >> 4) & 1;
  g_cpu.emulation = e_flag != 0;
  cpu_p_to_mirrors(&g_cpu);
  g_cpu.ram = g_ram;
  g_cpu.master_cycles = (uint64_t)total_cycles;
  g_cpu.cycles = g_cpu.master_cycles / 6;
  g_cpu.coprocessor_master_cycles = g_cpu.master_cycles;
  if (!cpu_dispatch_has_entry(&g_cpu, pc24)) {
    Dkc1ExternalError(error, error_size,
                      "saved CPU PC is absent from the recomp dispatch table");
    goto done;
  }

  Cpu *mirror = g_snes->cpu;
  mirror->a = g_cpu.A; mirror->x = g_cpu.X; mirror->y = g_cpu.Y;
  mirror->sp = g_cpu.S; mirror->pc = (uint16_t)reg_pc;
  mirror->dp = g_cpu.D; mirror->k = g_cpu.PB; mirror->db = g_cpu.DB;
  mirror->c = (p & 1) != 0; mirror->z = (p & 2) != 0;
  mirror->i = (p & 4) != 0; mirror->d = (p & 8) != 0;
  mirror->xf = (p & 0x10) != 0; mirror->mf = (p & 0x20) != 0;
  mirror->v = (p & 0x40) != 0; mirror->n = (p & 0x80) != 0;
  mirror->e = e_flag != 0;

  if (!Dkc1ApplyExternalApu(spc, cpu, spc_json, dsp, error, error_size) ||
      !Dkc1ApplyExternalPpu(io, cgram, oam, vram, ppu, (int)frame,
                            error, error_size)) goto done;

  /* SuperZSNES stores the $2000-$5FFF I/O window at index
   * (cpu_address - $2000).  PPU registers therefore begin at $0100,
   * CPU control registers at $2200, and DMA registers at $2300.  Do not
   * confuse this with the SNES register's low 12 bits: doing so silently
   * reads the unused $2200 mirror for $4200 and leaves a WAI snapshot
   * permanently parked because NMI appears disabled. */
  enum {
    kIoNmitimen = 0x2200,
    kIoHtimeLo = 0x2207,
    kIoHtimeHi = 0x2208,
    kIoVtimeLo = 0x2209,
    kIoVtimeHi = 0x220a,
    kIoHdmaen = 0x220c,
    kIoMemsel = 0x220d,
    kIoDmaBase = 0x2300,
  };

  dma_reset(g_snes->dma);
  for (int channel = 0; channel < 8; channel++) {
    for (int reg = 0; reg < 16; reg++)
      dma_write(g_snes->dma, (uint16_t)(channel * 16 + reg),
                io[kIoDmaBase + channel * 16 + reg]);
  }
  int64_t hdma_transfer = 0, hdma_terminated = 0;
  if (!Dkc1ExternalGetI64(ppu, "_doTransferHDMA", &hdma_transfer,
                          error, error_size) ||
      !Dkc1ExternalGetI64(ppu, "_terminatedHDMA", &hdma_terminated,
                          error, error_size)) goto done;
  for (int channel = 0; channel < 8; channel++) {
    uint8_t bit = (uint8_t)(1u << channel);
    g_snes->dma->channel[channel].hdmaActive =
        (io[kIoHdmaen] & bit) != 0;
    g_snes->dma->channel[channel].doTransfer = (hdma_transfer & bit) != 0;
    g_snes->dma->channel[channel].terminated = (hdma_terminated & bit) != 0;
  }
  g_snesrecomp_last_hdmaen = io[kIoHdmaen];
  g_memsel = io[kIoMemsel] & 1;

  g_snes->hPos = 0;
  g_snes->vPos = 0;
  g_snes->nmiEnabled = (io[kIoNmitimen] & 0x80) != 0;
  g_snes->vIrqEnabled = (io[kIoNmitimen] & 0x20) != 0;
  g_snes->hIrqEnabled = (io[kIoNmitimen] & 0x10) != 0;
  g_snes->autoJoyRead = (io[kIoNmitimen] & 1) != 0;
  g_snes->hTimer =
      (uint16_t)(io[kIoHtimeLo] | ((io[kIoHtimeHi] & 1) << 8));
  g_snes->vTimer =
      (uint16_t)(io[kIoVtimeLo] | ((io[kIoVtimeHi] & 1) << 8));
  int64_t wram_address = 0;
  if (!Dkc1ExternalGetI64(ppu, "_wramAddress", &wram_address,
                          error, error_size)) goto done;
  g_snes->ramAdr = (uint32_t)wram_address & 0x1ffffu;
  g_snes->inVblank = true;
  g_snes->inNmi = false;
  g_snes->inIrq = false;

  s_resume_pc = pc24;
  s_cpu_initialized = true;
  s_last_lle_result = 1;
  s_next_frame_master = g_cpu.master_cycles + kDkc1NtscFrameMasterClocks;
  snes_frame_counter = (int)frame;
  g_apu_last_sync_master = g_cpu.master_cycles;
  g_snes->beamMasterLast = g_cpu.master_cycles;
  interp_bridge_set_master_deadline(0);
  Dkc1ResetWidescreenShadow();
  Dkc1VideoResetPlacedActorPhases();
  ok = 1;

done:
  free(wram); free(spc); free(vram); free(io);
  free(manifest); free(master); free(cpu); free(spc_json); free(ppu); free(dsp);
  return ok;
}

/* ---- presentation-camera widescreen ------------------------------------
 * The stock logical camera keeps driving collision, exits, movement clamps,
 * and tile streaming. Generated visibility adapters may activate objects
 * that are genuinely visible in the host margins. The host renders those
 * margin columns in world space (WsShadow) and prefills terrain by decoding
 * the level map straight from ROM. */

static uint16_t Dkc1ReadWram16(uint16_t address) {
  return (uint16_t)g_ram[address] |
         ((uint16_t)g_ram[(uint16_t)(address + 1u)] << 8);
}

/* Independently gated until the complete cross-layout promotion corpus has
 * passed. These switches affect presentation only, never cartridge writes. */
static bool Dkc1WidescreenFeatureEnabled(const char *name) {
  const char *value = Dkc1FrameEnv(name);
  return value && value[0] == '1' && value[1] == '\0';
}

/* Promoted presentation fixes: on unless the variable is exactly "0".
 * PIXEL_BOUNDARIES, LIVE_SCROLL and SCROLL_REBASE keep the native 256-pixel
 * centre pixel-exact in the aquatic layouts (see docs/WIDESCREEN.md,
 * "Default aquatic presentation fixes"); "0" is the rollback. */
static bool Dkc1WidescreenFeatureDefaultOn(const char *name) {
  const char *value = Dkc1FrameEnv(name);
  return !(value && value[0] == '0' && value[1] == '\0');
}

static bool s_ws_shadow_active;
static bool s_ws_origin_valid[2];
static uint32_t s_ws_world_x[2];
static uint32_t s_ws_world_y[2];
/* WsShadow is a bounded cache, while DKC uses full 16-bit authored world
 * coordinates (bonus rooms can be near X=$9AF9 and vertical rooms above
 * Y=$5600). Indexing that cache with absolute tile coordinates silently
 * discarded every high-world margin cell. Keep decoder coordinates absolute
 * and project only cache keys into one stable scene-local window.
 *
 * X stays 512-pixel aligned to preserve the two 32-column tilemap-screen
 * parity. Y stays 256-pixel aligned to preserve the 32-row map wrap. */
static bool s_ws_shadow_origin_valid[2];
static uint32_t s_ws_shadow_origin_x[2];
static uint32_t s_ws_shadow_origin_y[2];
static Dkc1LevelLayout s_ws_layout;
/* Definition reads do not use one universal bank. The horizontal streamer
 * at $81:8705 keeps DB=$D5, while the vertical streamer at $81:8DFA restores
 * DB=$81 around definition reads. Some specialized rooms publish an
 * alternate bank in $D6. Calibration selects among those cartridge-authentic
 * candidates and proves the choice against the native rolling map. */
static uint8_t s_ws_definition_bank;
/* Map a tile in the presentation-keyed shadow back to the coordinates used
 * by the cartridge's level-map streamer. Usually zero; vertical ice rooms
 * intentionally phase BG1VOFS by $0100, which is -32 source tile rows. */
static int8_t s_ws_decode_tile_offset_x;
static int8_t s_ws_decode_tile_offset_y;
static int s_ws_layout_grace;  /* bounded transient calibration misses */
static bool s_ws_trace_reset_pending;

typedef struct Dkc1WsIdentity {
  uint16_t mode;
  uint16_t level;
  uint16_t entrance;
  uint64_t source_signature;
  uint8_t bgmode;
  uint8_t bgsc[4];
  uint8_t main_mask;
  uint8_t sub_mask;
  uint8_t wide_layer_mask;
  int8_t terrain_layer;
} Dkc1WsIdentity;

enum Dkc1WsIdentityChange {
  kDkc1WsIdentityMode = 1u << 0,
  kDkc1WsIdentityLevel = 1u << 1,
  kDkc1WsIdentityEntrance = 1u << 2,
  kDkc1WsIdentitySource = 1u << 3,
  kDkc1WsIdentityBgMode = 1u << 4,
  kDkc1WsIdentityBgSc = 1u << 5,
  kDkc1WsIdentityScreenMasks = 1u << 6,
  kDkc1WsIdentityWideMask = 1u << 7,
  kDkc1WsIdentityTerrainLayer = 1u << 8,
};

static bool s_ws_identity_valid;
static Dkc1WsIdentity s_ws_identity;
static int s_ws_last_presentation_extra = -1;

enum {
  kDkc1WsSaveMagic = 0x38535744u, /* "DWS8" */
  kDkc1WsSaveVersion = 1,
  kDkc1WsSaveMaximumBytes = 64 * 1024 * 1024,
};

typedef struct Dkc1WidescreenSnapshot {
  uint32_t magic;
  uint32_t version;
  uint32_t shadowSize;
  uint32_t videoSize;
  uint8_t shadowActive;
  uint8_t originValid[2];
  uint8_t shadowOriginValid[2];
  uint8_t identityValid;
  uint8_t traceResetPending;
  uint8_t terrainReady;
  uint8_t definitionBank;
  /* These consume the two bytes that were structure padding in v1, keeping
   * the wire size and every following field byte-exact for old snapshots. */
  int8_t decodeTileOffsetX;
  int8_t decodeTileOffsetY;
  int32_t presentationBias;
  uint32_t worldX[2];
  uint32_t worldY[2];
  uint32_t shadowOriginX[2];
  uint32_t shadowOriginY[2];
  int32_t layout;
  int32_t layoutGrace;
  Dkc1WsIdentity identity;
} Dkc1WidescreenSnapshot;

static void Dkc1SaveWidescreenSnapshot(SaveLoadInfo *sli) {
  Dkc1WidescreenSnapshot snapshot;
  memset(&snapshot, 0, sizeof snapshot);
  snapshot.magic = kDkc1WsSaveMagic;
  snapshot.version = kDkc1WsSaveVersion;
  snapshot.shadowActive = s_ws_shadow_active ? 1u : 0u;
  snapshot.originValid[0] = s_ws_origin_valid[0] ? 1u : 0u;
  snapshot.originValid[1] = s_ws_origin_valid[1] ? 1u : 0u;
  snapshot.shadowOriginValid[0] =
      s_ws_shadow_origin_valid[0] ? 1u : 0u;
  snapshot.shadowOriginValid[1] =
      s_ws_shadow_origin_valid[1] ? 1u : 0u;
  snapshot.identityValid = s_ws_identity_valid ? 1u : 0u;
  snapshot.traceResetPending = s_ws_trace_reset_pending ? 1u : 0u;
  snapshot.terrainReady = Dkc1VideoTerrainReady() ? 1u : 0u;
  snapshot.presentationBias = Dkc1VideoPresentationBias();
  memcpy(snapshot.worldX, s_ws_world_x, sizeof snapshot.worldX);
  memcpy(snapshot.worldY, s_ws_world_y, sizeof snapshot.worldY);
  memcpy(snapshot.shadowOriginX, s_ws_shadow_origin_x,
         sizeof snapshot.shadowOriginX);
  memcpy(snapshot.shadowOriginY, s_ws_shadow_origin_y,
         sizeof snapshot.shadowOriginY);
  snapshot.layout = (int32_t)s_ws_layout;
  snapshot.definitionBank = s_ws_definition_bank;
  snapshot.decodeTileOffsetX = s_ws_decode_tile_offset_x;
  snapshot.decodeTileOffsetY = s_ws_decode_tile_offset_y;
  snapshot.layoutGrace = s_ws_layout_grace;
  snapshot.identity = s_ws_identity;

  const size_t shadow_size = WsShadowSnapshotSize();
  uint8_t *shadow = NULL;
  uint8_t *video = NULL;
  if (shadow_size && shadow_size <= kDkc1WsSaveMaximumBytes &&
      shadow_size <= UINT32_MAX) {
    shadow = (uint8_t *)malloc(shadow_size);
    if (shadow && WsShadowSnapshotSave(shadow, shadow_size))
      snapshot.shadowSize = (uint32_t)shadow_size;
    else {
      free(shadow);
      shadow = NULL;
    }
  }
  const size_t video_size = Dkc1VideoSnapshotSize();
  if (video_size && video_size <= UINT32_MAX) {
    video = (uint8_t *)malloc(video_size);
    if (video && Dkc1VideoSnapshotSave(video, video_size))
      snapshot.videoSize = (uint32_t)video_size;
    else {
      free(video);
      video = NULL;
    }
  }
  sli->func(sli, &snapshot, sizeof snapshot);
  if (snapshot.shadowSize)
    sli->func(sli, shadow, snapshot.shadowSize);
  if (snapshot.videoSize)
    sli->func(sli, video, snapshot.videoSize);
  free(shadow);
  free(video);
}

static bool Dkc1LoadWidescreenSnapshot(SaveLoadInfo *sli) {
  Dkc1WidescreenSnapshot snapshot;
  memset(&snapshot, 0, sizeof snapshot);
  sli->func(sli, &snapshot, sizeof snapshot);
  if (snapshot.magic != kDkc1WsSaveMagic ||
      snapshot.version != kDkc1WsSaveVersion || !snapshot.shadowSize ||
      snapshot.shadowSize > kDkc1WsSaveMaximumBytes || !snapshot.videoSize ||
      snapshot.videoSize > 1024u * 1024u ||
      snapshot.layout < kDkc1LayoutUnknown ||
      snapshot.layout > kDkc1LayoutVertical ||
      snapshot.layoutGrace < 0 || snapshot.layoutGrace > 2 ||
      snapshot.identity.terrain_layer < -1 ||
      snapshot.identity.terrain_layer > 3)
    return false;
  uint8_t *shadow = (uint8_t *)malloc(snapshot.shadowSize);
  uint8_t *video = (uint8_t *)malloc(snapshot.videoSize);
  if (!shadow || !video) {
    free(shadow);
    free(video);
    return false;
  }
  sli->func(sli, shadow, snapshot.shadowSize);
  sli->func(sli, video, snapshot.videoSize);
  const bool restored = WsShadowSnapshotLoad(shadow, snapshot.shadowSize) &&
                        Dkc1VideoSnapshotLoad(video, snapshot.videoSize);
  free(shadow);
  free(video);
  if (!restored)
    return false;

  s_ws_shadow_active = snapshot.shadowActive != 0;
  s_ws_origin_valid[0] = snapshot.originValid[0] != 0;
  s_ws_origin_valid[1] = snapshot.originValid[1] != 0;
  s_ws_shadow_origin_valid[0] = snapshot.shadowOriginValid[0] != 0;
  s_ws_shadow_origin_valid[1] = snapshot.shadowOriginValid[1] != 0;
  s_ws_identity_valid = snapshot.identityValid != 0;
  s_ws_trace_reset_pending = snapshot.traceResetPending != 0;
  memcpy(s_ws_world_x, snapshot.worldX, sizeof s_ws_world_x);
  memcpy(s_ws_world_y, snapshot.worldY, sizeof s_ws_world_y);
  memcpy(s_ws_shadow_origin_x, snapshot.shadowOriginX,
         sizeof s_ws_shadow_origin_x);
  memcpy(s_ws_shadow_origin_y, snapshot.shadowOriginY,
         sizeof s_ws_shadow_origin_y);
  s_ws_layout = (Dkc1LevelLayout)snapshot.layout;
  s_ws_definition_bank = snapshot.definitionBank;
  s_ws_decode_tile_offset_x = snapshot.decodeTileOffsetX;
  s_ws_decode_tile_offset_y = snapshot.decodeTileOffsetY;
  s_ws_layout_grace = snapshot.layoutGrace;
  /* Earlier host snapshots used this byte as zeroed padding. Never let an
   * old retained shadow resume with an unproven definition-bank choice. */
  if (s_ws_layout != kDkc1LayoutUnknown && s_ws_definition_bank == 0) {
    s_ws_shadow_active = false;
    s_ws_layout = kDkc1LayoutUnknown;
    s_ws_decode_tile_offset_x = 0;
    s_ws_decode_tile_offset_y = 0;
    s_ws_layout_grace = 0;
    Dkc1VideoSetTerrainReady(false);
  }
  s_ws_identity = snapshot.identity;
  Dkc1VideoSetPresentationBias(snapshot.presentationBias);
  Dkc1VideoSetTerrainReady(snapshot.terrainReady != 0);
  return true;
}

static uint32_t Dkc1BlendDebugColor(uint32_t pixel, uint32_t color) {
  /* Keep the rendered image legible beneath a 50% false-color wash. */
  uint32_t rb = ((pixel & 0x00ff00ffu) + (color & 0x00ff00ffu)) >> 1;
  uint32_t g = ((pixel & 0x0000ff00u) + (color & 0x0000ff00u)) >> 1;
  return (pixel & 0xff000000u) | (rb & 0x00ff00ffu) |
         (g & 0x0000ff00u);
}

static void Dkc1ApplyProvenanceOverlay(uint8_t wide_layer_mask) {
  if (!WsShadowDebugProvenanceEnabled() || !g_ppu->renderBuffer ||
      !Dkc1VideoIsWidescreen() || !wide_layer_mask)
    return;

  int layer = Dkc1VideoTerrainLayer(
      wide_layer_mask, g_ppu->bgXsc, Dkc1ReadWram16(0x1b13));
  const uint8_t selected_bg = (uint8_t)(g_snes_ppu_dbg_layer_mask & 0x0fu);
  if (selected_bg && !(selected_bg & (uint8_t)(selected_bg - 1u))) {
    for (int candidate = 0; candidate < 4; candidate++)
      if (selected_bg & (1u << candidate)) layer = candidate;
  }
  if (layer < 0 || layer >= 4)
    return;

  const int extra = Dkc1VideoExtra();
  const int width = Dkc1VideoWidth();
  const bool repeated = (g_ppu->wsLayerRepeat & (1u << layer)) != 0;
  static const uint32_t colors[] = {
      0x00000000u, /* none */
      0x0000d040u, /* captured: green */
      0x0000d8ffu, /* ROM prefill: cyan */
      0x00e000d0u, /* periodic fold: magenta */
      0x00707070u, /* verified blank: gray */
      0x00ff8020u, /* valid 64-column raw continuation: blue */
      0x00ff2020u, /* raw circular-VRAM fallback: red */
      0x00ffd020u, /* native edge repeat: yellow */
  };
  for (int y = 0; y < kDkc1VideoHeight; y++) {
    uint32_t *row =
        (uint32_t *)(g_ppu->renderBuffer + (size_t)y * g_ppu->renderPitch);
    for (int out_x = 0; out_x < width; out_x++) {
      const int screen_x = out_x - extra;
      if (screen_x >= 0 && screen_x < kDkc1VideoNativeWidth)
        continue;
      uint8_t source = repeated ? 6u :
          WsShadowDebugProvenanceAt(layer, screen_x, y);
      if (source < sizeof colors / sizeof colors[0] && source != 0)
        row[out_x] = Dkc1BlendDebugColor(row[out_x], colors[source]);
    }
  }
}

static uint64_t Dkc1LevelSourceSignature(void) {
  const uint64_t bank = g_ram[0x00d5];
  const uint64_t metatile_bank = g_ram[0x00d6];
  const uint64_t map = Dkc1ReadWram16(0x00d3);
  const uint64_t metatiles = Dkc1ReadWram16(0x1b11);
  const uint64_t vram = Dkc1ReadWram16(0x1b13);
  return bank | (map << 8) | (metatiles << 24) | (vram << 40) |
         (metatile_bank << 56);
}

static Dkc1WsIdentity Dkc1BuildWidescreenIdentity(uint8_t wide_layer_mask,
                                                  int terrain_layer) {
  Dkc1WsIdentity identity;
  memset(&identity, 0, sizeof identity);
  identity.mode = Dkc1ReadWram16(0x0032);
  identity.level = Dkc1ReadWram16(0x0030);
  identity.entrance = Dkc1ReadWram16(0x003e);
  identity.source_signature = Dkc1LevelSourceSignature();
  identity.bgmode = g_ppu->bgmode;
  memcpy(identity.bgsc, g_ppu->bgXsc, sizeof identity.bgsc);
  identity.main_mask = g_ppu->screenEnabled[0];
  identity.sub_mask = g_ppu->screenEnabled[1];
  identity.wide_layer_mask = wide_layer_mask;
  identity.terrain_layer = (int8_t)terrain_layer;
  return identity;
}

static uint32_t Dkc1WidescreenIdentityDiff(const Dkc1WsIdentity *old,
                                           const Dkc1WsIdentity *current) {
  if (!s_ws_identity_valid)
    return UINT32_MAX;
  uint32_t changed = 0;
  if (old->mode != current->mode) changed |= kDkc1WsIdentityMode;
  if (old->level != current->level) changed |= kDkc1WsIdentityLevel;
  if (old->entrance != current->entrance)
    changed |= kDkc1WsIdentityEntrance;
  if (old->source_signature != current->source_signature)
    changed |= kDkc1WsIdentitySource;
  if (old->bgmode != current->bgmode) changed |= kDkc1WsIdentityBgMode;
  if (memcmp(old->bgsc, current->bgsc, sizeof old->bgsc) != 0)
    changed |= kDkc1WsIdentityBgSc;
  if (old->main_mask != current->main_mask ||
      old->sub_mask != current->sub_mask)
    changed |= kDkc1WsIdentityScreenMasks;
  if (old->wide_layer_mask != current->wide_layer_mask)
    changed |= kDkc1WsIdentityWideMask;
  if (old->terrain_layer != current->terrain_layer)
    changed |= kDkc1WsIdentityTerrainLayer;
  return changed;
}

static uint64_t Dkc1WidescreenIdentityHash(const Dkc1WsIdentity *identity) {
  uint64_t hash = UINT64_C(1469598103934665603);
#define DKC1_IDENTITY_MIX(value)                                          \
  do {                                                                   \
    hash ^= (uint64_t)(value);                                           \
    hash *= UINT64_C(1099511628211);                                     \
  } while (0)
  DKC1_IDENTITY_MIX(identity->mode);
  DKC1_IDENTITY_MIX(identity->level);
  DKC1_IDENTITY_MIX(identity->entrance);
  DKC1_IDENTITY_MIX(identity->source_signature);
  DKC1_IDENTITY_MIX(identity->bgmode);
  for (int i = 0; i < 4; i++) DKC1_IDENTITY_MIX(identity->bgsc[i]);
  DKC1_IDENTITY_MIX(identity->main_mask);
  DKC1_IDENTITY_MIX(identity->sub_mask);
  DKC1_IDENTITY_MIX(identity->wide_layer_mask);
  DKC1_IDENTITY_MIX((uint8_t)identity->terrain_layer);
#undef DKC1_IDENTITY_MIX
  return hash;
}

static void Dkc1ClearWidescreenShadow(bool clear_identity) {
  const bool had_state = s_ws_shadow_active ||
                         s_ws_layout != kDkc1LayoutUnknown;
  if (s_ws_shadow_active)
    WsShadowReset();
  s_ws_shadow_active = false;
  memset(s_ws_origin_valid, 0, sizeof s_ws_origin_valid);
  memset(s_ws_shadow_origin_valid, 0, sizeof s_ws_shadow_origin_valid);
  memset(s_ws_shadow_origin_x, 0, sizeof s_ws_shadow_origin_x);
  memset(s_ws_shadow_origin_y, 0, sizeof s_ws_shadow_origin_y);
  s_ws_layout = kDkc1LayoutUnknown;
  s_ws_definition_bank = 0;
  s_ws_decode_tile_offset_x = 0;
  s_ws_decode_tile_offset_y = 0;
  s_ws_layout_grace = 0;
  if (clear_identity) {
    s_ws_identity_valid = false;
    memset(&s_ws_identity, 0, sizeof s_ws_identity);
  }
  Dkc1VideoSetPresentationBias(0);
  Dkc1VideoSetTerrainReady(false);
  if (had_state)
    s_ws_trace_reset_pending = true;
}

static void Dkc1ResetWidescreenShadow(void) {
  Dkc1ClearWidescreenShadow(true);
}

/* A rejected frame must discard retained pixels/layout confidence but retain
 * the observed hard identity. This prevents repeated provisional cold starts
 * while still requiring a fresh calibration before any later commit. */
static void Dkc1RejectWidescreenShadow(void) {
  Dkc1ClearWidescreenShadow(false);
}

/* Level-wall presentation for this frame (dkc1_edge_policy.h). A symmetric
 * wide viewport centered on camera X=lower asks for world columns before the
 * level. The original answer shifted the presentation center inward by up to
 * one margin, which kept the wide frame inside the level but froze the
 * picture for the first margin of camera travel away from a wall while every
 * screen-space sprite slid across it. The default now keeps the view locked
 * to the cartridge camera and mirrors the authored terrain past the wall;
 * the shift remains selectable. Collision, exits, camera bounds, and
 * simulation are untouched by every policy. */
/* The camera range the presentation may show. Normally the cartridge's
 * published bounds ($1B23/$1B25). DKC collapses them to lock the camera,
 * e.g. after a boss falls (Very Gnawty's 0..256 becomes 0..0 for the
 * defeat sequence). The room's art does not change, so a collapsed range
 * falls back to the last usable range published within the same hard scene
 * identity: a lock never outlives the room, and any identity change forgets
 * it. The camera must still lie inside that range.
 *
 * Rooms locked from their first frame (the Necky and Dumb Drum lairs at
 * 256..256) have no such range and stay centered: at their camera height
 * the shared lair map holds no terrain left of X=256, so a wider view would
 * show empty cells. Gameplay never reads this: collision, exits and the
 * logical camera keep the stock bounds. */
static bool s_ws_range_valid;
static uint64_t s_ws_range_identity;
static uint32_t s_ws_range_lower, s_ws_range_upper;

static bool Dkc1CameraRangeUsable(uint32_t lower, uint32_t upper) {
  return upper >= lower && upper - lower >= (uint32_t)Dkc1VideoExtra() * 2u;
}

static void Dkc1PresentationCameraRange(uint32_t *lower, uint32_t *upper) {
  *lower = Dkc1ReadWram16(0x1b23);
  *upper = Dkc1ReadWram16(0x1b25);
  if (Dkc1VideoExtra() <= 0 || Dkc1CameraRangeUsable(*lower, *upper))
    return;
  const uint32_t camera_x = Dkc1ReadWram16(0x088b);
  if (s_ws_range_valid && s_ws_identity_valid &&
      s_ws_range_identity == Dkc1WidescreenIdentityHash(&s_ws_identity) &&
      camera_x >= s_ws_range_lower && camera_x <= s_ws_range_upper) {
    *lower = s_ws_range_lower;
    *upper = s_ws_range_upper;
  }
}

static void Dkc1WidescreenPresentation(Dkc1EdgePresentation *edge) {
  uint32_t lower, upper;
  Dkc1PresentationCameraRange(&lower, &upper);
  Dkc1VideoEdgePresentation(Dkc1ReadWram16(0x088b), lower, upper, edge);
}

static int Dkc1WidescreenPresentationBias(void) {
  Dkc1EdgePresentation edge;
  Dkc1WidescreenPresentation(&edge);
  return edge.bias;
}

/* Word address of a tile in a 64x32 SNES tilemap (world-keyed rolling map:
 * the column streamer at $81:883F keys VRAM columns by cameraX>>3 mod 64). */
static uint16_t Dkc1RollingMapWord(uint16_t map_base, uint32_t tile_x,
                                   uint32_t tile_y) {
  uint16_t word = (uint16_t)(map_base + ((tile_y & 0x1fu) << 5) +
                             (tile_x & 0x1fu));
  if (tile_x & 0x20u)
    word = (uint16_t)(word + 0x400u);
  return word;
}

/* Score a candidate layout by decoding the native viewport from ROM and
 * comparing with the live rolling tilemap. Dynamic tiles (animation, item
 * pickups) legitimately mismatch, so the gate is a ratio, not equality. */
static int Dkc1CalibrateLayout(Dkc1LevelLayout layout, uint16_t ppu_map_base,
                               uint8_t map_bank, uint8_t definition_bank,
                               uint16_t map_base,
                               uint16_t metatile_base, uint32_t world_x,
                               uint32_t world_y, int *decodable_out) {
  int matches = 0, decodable = 0;
  for (int row = 0; row < 28; row += 2) {
    for (int col = 0; col < 32; col += 2) {
      const uint32_t wtx = (world_x >> 3) + (uint32_t)col;
      const uint32_t wty = (world_y >> 3) + (uint32_t)row;
      uint16_t decoded;
      if (!Dkc1VideoDecodeLevelTile(layout, map_bank, definition_bank,
                                    map_base, metatile_base, wtx, wty,
                                    &decoded))
        continue;
      decodable++;
      const uint16_t live =
          g_ppu->vram[Dkc1RollingMapWord(ppu_map_base, wtx, wty) & 0x7fffu];
      if (live == decoded)
        matches++;
    }
  }
  if (decodable_out)
    *decodable_out = decodable;
  return matches;
}

static int Dkc1DefinitionBankCandidates(Dkc1LevelLayout layout,
                                        uint8_t map_bank,
                                        uint8_t alternate_bank,
                                        uint8_t banks[2]) {
  /* Mirror the actual DB ownership of each standard stream body. Horizontal
   * CODE_818705 reads both map and definitions with DB=$D5. Vertical
   * CODE_818DFA temporarily loads $D5 for map cells, then restores PB=$81
   * before definition reads. $D6 remains a real alternate used by special
   * maps such as the D0 underwater definitions, but it must earn acceptance
   * against the live native tilemap instead of overriding every level. */
  banks[0] = layout == kDkc1LayoutHorizontal ? map_bank : 0x81u;
  int count = 1;
  if (alternate_bank != 0 && alternate_bank != banks[0])
    banks[count++] = alternate_bank;
  return count;
}

static int64_t Dkc1NearestTileDelta(uint32_t source_pixels,
                                    uint32_t presentation_pixels) {
  /* Camera smoothing can leave the cartridge map coordinate one to four
   * pixels ahead of or behind the PPU scroll. Rounding each absolute source
   * down to a tile before subtracting turns that harmless sub-tile drift into
   * a whole-column source change whenever only one side crosses an 8px
   * boundary. Quantize the signed pixel delta instead, resolving an exact
   * half-tile tie toward zero: smoothing drift stays zero, while a real
   * five-pixel crossing advances and authored phases such as the ice cave's
   * 512px vertical offset remain an exact +/-64 tiles across the PPU's
   * 1024px wrap. */
  const int64_t pixel_delta =
      (int64_t)source_pixels - (int64_t)presentation_pixels;
  return pixel_delta >= 0 ? (pixel_delta + 3) / 8
                          : (pixel_delta - 3) / 8;
}

/* Prove that an empty lateral metatile belongs to a vertical room's authored
 * wall boundary without consulting a level or entrance ID. Horizontal maps
 * use their side cells as forward/backward terrain, so an empty cell there is
 * never evidence for continuation. For a vertical map, accept only a wholly
 * transparent target and a fully populated source between it and the stock
 * viewport. A partial intervening metatile is an authored opening and fails
 * closed. Requiring the same empty/full pair in an adjacent metatile row
 * distinguishes a continuing wall from an isolated platform or decoration.
 *
 * West margins retain the stock-edge source because cells farther west are
 * outside the cartridge viewport. East margins may use the nearest complete
 * authored block on the path back to the stock edge; this covers a complete
 * offscreen wall block followed by unused transparent map cells. */
typedef struct Dkc1TerrainContext {
  uint8_t map_bank, definition_bank;
  uint16_t map_base, metatile_base, character_base;
  uint8_t fill[2048];
} Dkc1TerrainContext;

static bool Dkc1TerrainReadCell(void *opaque, uint32_t x, uint32_t y,
                               uint16_t *cell) {
  const Dkc1TerrainContext *ctx = opaque;
  return Dkc1VideoReadVerticalMetatile(ctx->map_bank, ctx->map_base,
                                      x, y, cell);
}

static Dkc1TerrainFill Dkc1TerrainClassifyCell(void *opaque, uint32_t x,
                                              uint32_t y) {
  Dkc1TerrainContext *ctx = opaque;
  uint16_t cell;
  if (!Dkc1TerrainReadCell(ctx, x, y, &cell))
    return kDkc1TerrainUnknown;
  const unsigned id = cell & 0x07ffu;
  if (ctx->fill[id])
    return (Dkc1TerrainFill)ctx->fill[id];
  bool empty, full;
  if (!Dkc1VideoClassifyLevelMetatile(
          kDkc1LayoutVertical, ctx->map_bank, ctx->definition_bank,
          ctx->map_base, ctx->metatile_base, x, y, g_ppu->vram, 0x8000u,
          ctx->character_base, &empty, &full))
    return kDkc1TerrainUnknown;
  const Dkc1TerrainFill fill = empty ? kDkc1TerrainEmpty
                                  : full ? kDkc1TerrainFull
                                         : kDkc1TerrainPartial;
  ctx->fill[id] = (uint8_t)fill;
  return fill;
}

static bool Dkc1FindVerticalBoundarySource(
    Dkc1LevelLayout layout, uint8_t map_bank, uint8_t definition_bank,
    uint16_t map_base, uint16_t metatile_base, int side,
    uint32_t target_metatile_x, uint32_t edge_metatile_x,
    uint32_t metatile_y, uint16_t character_base,
    uint32_t *source_metatile_x) {
  if (!source_metatile_x || layout != kDkc1LayoutVertical ||
      side < 0 || side > 1)
    return false;
  if ((side == 0 && target_metatile_x >= edge_metatile_x) ||
      (side == 1 && target_metatile_x <= edge_metatile_x))
    return false;

  bool target_empty = false, target_full = false;
  if (!Dkc1VideoClassifyLevelMetatile(
          layout, map_bank, definition_bank, map_base, metatile_base,
          target_metatile_x, metatile_y, g_ppu->vram, 0x8000u,
          character_base, &target_empty, &target_full) || !target_empty)
    return false;

  uint32_t source_x = edge_metatile_x;
  bool source_found = false;
  if (side == 0) {
    bool source_empty = false, source_full = false;
    source_found = Dkc1VideoClassifyLevelMetatile(
        layout, map_bank, definition_bank, map_base, metatile_base,
        source_x, metatile_y, g_ppu->vram, 0x8000u, character_base,
        &source_empty, &source_full) && source_full;
  } else {
    for (uint32_t candidate = target_metatile_x - 1u;; candidate--) {
      bool candidate_empty = false, candidate_full = false;
      if (!Dkc1VideoClassifyLevelMetatile(
              layout, map_bank, definition_bank, map_base, metatile_base,
              candidate, metatile_y, g_ppu->vram, 0x8000u,
              character_base, &candidate_empty, &candidate_full))
        return false;
      if (candidate_full) {
        source_x = candidate;
        source_found = true;
        break;
      }
      if (!candidate_empty)
        return false;
      if (candidate == edge_metatile_x)
        break;
    }
  }
  if (!source_found)
    return false;

  int corroborating_rows = 1;
  for (int delta = -1; delta <= 1; delta += 2) {
    if (delta < 0 && metatile_y == 0)
      continue;
    const uint32_t neighbor_y = (uint32_t)((int64_t)metatile_y + delta);
    bool neighbor_target_empty = false, neighbor_target_full = false;
    bool neighbor_source_empty = false, neighbor_source_full = false;
    if (Dkc1VideoClassifyLevelMetatile(
            layout, map_bank, definition_bank, map_base, metatile_base,
            target_metatile_x, neighbor_y, g_ppu->vram, 0x8000u,
            character_base, &neighbor_target_empty, &neighbor_target_full) &&
        Dkc1VideoClassifyLevelMetatile(
            layout, map_bank, definition_bank, map_base, metatile_base,
            source_x, neighbor_y, g_ppu->vram, 0x8000u, character_base,
            &neighbor_source_empty, &neighbor_source_full) &&
        neighbor_target_empty && neighbor_source_full)
      corroborating_rows++;
  }
  if (corroborating_rows < 2)
    return false;

  *source_metatile_x = source_x;
  return true;
}

static int Dkc1PeekLayerHoldBias(int layer, int terrain, int bias);
/* Diagnostic only: which check last refused the widescreen shadow, so a
 * long in-level fallback to the centered 4:3 view can be explained from the
 * log (see Dkc1NoteCenteredFallback). The value is the check's source line. */
static int s_ws_reject_site;

/* Terrain hold. The edge policy derives its bias from the cartridge camera
 * ($088B), but the terrain's real scroll trails that camera by a varying
 * 0-3 pixels, so camera-based bias made a held view wobble. While held the
 * terrain is pinned to the scroll it had when the hold began; the result is
 * also the presentation bias for sprites and the shadow, so sprites keep
 * the cartridge's own relation to the terrain. Any leftover offset on
 * release is spread over the next camera travel instead of snapping. */
enum { kDkc1HoldEaseTravel = 64 };
static bool s_terrain_hold_active;
static uint16_t s_terrain_hold_scroll;
static float s_terrain_hold_ease;
static uint16_t s_terrain_prev_scroll;
static bool s_terrain_prev_valid;
static int s_terrain_travel;

static int Dkc1WrapDelta1024(uint16_t now, uint16_t before) {
  int delta = (int)((now - before) & 0x3ffu);
  return delta >= 0x200 ? delta - 0x400 : delta;
}

static int Dkc1RoundEase(float e) {
  return (int)(e < 0 ? e - 0.5f : e + 0.5f);
}

static float Dkc1DecayEase(float e) {
  const float keep = 1.0f - (float)s_terrain_travel / kDkc1HoldEaseTravel;
  e *= keep > 0.0f ? keep : 0.0f;
  return e > -0.5f && e < 0.5f ? 0.0f : e;
}

static void Dkc1ResetTerrainHold(void) {
  s_terrain_hold_active = false;
  s_terrain_hold_ease = 0.0f;
  s_terrain_prev_valid = false;
  s_terrain_travel = 0;
}

static int Dkc1StabilizeTerrainBias(int bias, uint16_t scroll) {
  s_terrain_travel = s_terrain_prev_valid
      ? abs(Dkc1WrapDelta1024(scroll, s_terrain_prev_scroll)) : 0;
  if (s_terrain_travel > 64)
    s_terrain_travel = 64;
  s_terrain_prev_scroll = scroll;
  s_terrain_prev_valid = true;
  if (bias != 0) {
    if (!s_terrain_hold_active) {
      s_terrain_hold_scroll =
          (uint16_t)(scroll + bias + Dkc1RoundEase(s_terrain_hold_ease));
      s_terrain_hold_ease = 0.0f;
      s_terrain_hold_active = true;
    }
    int out = Dkc1WrapDelta1024(s_terrain_hold_scroll, scroll);
    /* A real camera jump (respawn, warp) re-pins instead of dragging. */
    if (abs(out - bias) > 16) {
      s_terrain_hold_scroll = (uint16_t)(scroll + bias);
      out = bias;
    }
    return out;
  }
  if (s_terrain_hold_active) {
    s_terrain_hold_ease =
        (float)Dkc1WrapDelta1024(s_terrain_hold_scroll, scroll);
    s_terrain_hold_active = false;
  }
  const int out = Dkc1RoundEase(s_terrain_hold_ease);
  s_terrain_hold_ease = Dkc1DecayEase(s_terrain_hold_ease);
  return out;
}

/* Report a gameplay fallback to the centered 4:3 view that lasts longer
 * than half a second. Short ones are expected (level entry fade, respawn);
 * a long one during play means a shadow check kept refusing, and the
 * reject site says which. */
static void Dkc1NoteCenteredFallback(bool centered, uint8_t wide_layer_mask) {
  static uint32_t run;
  static uint32_t start_frame;
  static int start_site;
  const bool gameplay = Dkc1ReadWram16(0x0032) == 0 && wide_layer_mask != 0;
  if (!centered || !gameplay) {
    if (run > 30)
      fprintf(stderr,
              "widescreen: centered 4:3 fallback for %u frames from frame %u "
              "(level %04x, camera %u, reject site %d)\n",
              run, start_frame, Dkc1ReadWram16(0x003e),
              Dkc1ReadWram16(0x088b), start_site);
    run = 0;
    return;
  }
  if (run == 0) {
    start_frame = snes_frame_counter;
    start_site = s_ws_reject_site;
  }
  run++;
  if (run == 31)
    fprintf(stderr,
            "widescreen: centered 4:3 fallback started at frame %u "
            "(level %04x, camera %u, reject site %d)\n",
            start_frame, Dkc1ReadWram16(0x003e), Dkc1ReadWram16(0x088b),
            s_ws_reject_site);
}

/* The factory foregrounds (Oil Drum Alley, Blackout Basement) are a 512-pixel
 * loop: BG1 is a 64x64 map filled from metatile columns 0..15 of the level map
 * (the part left of the camera's lower bound), scrolled at about twice the
 * camera speed. The cartridge only rewrites columns as they scroll in, so a
 * world-keyed margin has no history ahead of the view and a pillar arriving
 * from the right popped in at the native edge. When every entry of the live
 * 64x64 map equals that ROM loop, the hardware ring already holds the
 * continuation on both sides and is served for misses. Any mismatch keeps
 * the ordinary blank fallback. */
static bool Dkc1ForegroundLoopVerified(int layer, int terrain_layer,
                                       uint8_t map_bank,
                                       uint8_t definition_bank,
                                       uint16_t map_base,
                                       uint16_t metatile_base) {
  if (layer == terrain_layer || s_ws_layout != kDkc1LayoutHorizontal ||
      !PPU_bgTilemapWider(g_ppu, layer) ||
      !PPU_bgTilemapHigher(g_ppu, layer) || PPU_bigTiles(g_ppu, layer))
    return false;
  const uint16_t base = (uint16_t)PPU_bgTilemapAdr(g_ppu, layer);
  for (uint32_t ty = 0; ty < 64; ty++) {
    for (uint32_t tx = 0; tx < 64; tx++) {
      uint16_t decoded;
      if (!Dkc1VideoDecodeLevelTile(kDkc1LayoutHorizontal, map_bank,
                                    definition_bank, map_base, metatile_base,
                                    tx, ty, &decoded))
        return false;
      const uint16_t word = (uint16_t)(
          base + (tx >= 32 ? 0x400u : 0u) + (ty >= 32 ? 0x800u : 0u) +
          ((ty & 31u) << 5) + (tx & 31u));
      if (g_ppu->vram[word & 0x7fffu] != decoded)
        return false;
    }
  }
  return true;
}

static bool Dkc1PrepareWidescreenShadow(uint8_t layer_mask,
                                        int presentation_bias,
                                        bool cartridge_stream_ready,
                                        bool *stream_bootstrap_rejected,
                                        bool *cache_rebased,
                                        Dkc1WsTraceFrame *trace) {
  if (stream_bootstrap_rejected)
    *stream_bootstrap_rejected = false;
  const uint32_t camera_x = Dkc1ReadWram16(0x088b);
  const uint32_t camera_y = Dkc1ReadWram16(0x0895);
  const uint16_t stream_vram = Dkc1ReadWram16(0x1b13);
  const uint8_t map_bank = g_ram[0x00d5];
  const uint8_t alternate_definition_bank = g_ram[0x00d6];
  const uint16_t map_base = Dkc1ReadWram16(0x00d3);
  const uint16_t metatile_base = Dkc1ReadWram16(0x1b11);
  const int terrain_layer =
      Dkc1VideoTerrainLayer(layer_mask, g_ppu->bgXsc, stream_vram);
  const Dkc1WsIdentity identity =
      Dkc1BuildWidescreenIdentity(layer_mask, terrain_layer);
  const bool identity_was_valid = s_ws_identity_valid;
  const uint32_t identity_change =
      Dkc1WidescreenIdentityDiff(&s_ws_identity, &identity);
  if (trace) {
    trace->identity_hash = Dkc1WidescreenIdentityHash(&identity);
    trace->identity_change_mask = identity_change;
  }
  if (identity_change != 0) {
    if (trace) {
      trace->identity_reset = true;
      trace->source_reset = !identity_was_valid ||
          (identity_change & kDkc1WsIdentitySource) != 0;
    }
    /* Hard scene changes are authoritative. Discard retained pixels before
     * looking at soft tile agreement, then remember this identity so repeated
     * unsupported frames do not manufacture cold-start history. */
    Dkc1ClearWidescreenShadow(false);
    s_ws_identity = identity;
    s_ws_identity_valid = true;
  }

  /* Source pointers and a Mode-1 shape become visible several frames before
   * DKC publishes usable logical camera bounds at level entry. During that
   * interval the same bytes can strongly resemble the wrong map layout. A
   * viewport cannot expose both margins until the camera range itself spans
   * the requested extension, so fail closed without touching shadow history. */
  if (Dkc1CameraRangeUsable(Dkc1ReadWram16(0x1b23), Dkc1ReadWram16(0x1b25))) {
    s_ws_range_valid = true;
    s_ws_range_identity = Dkc1WidescreenIdentityHash(&identity);
    s_ws_range_lower = Dkc1ReadWram16(0x1b23);
    s_ws_range_upper = Dkc1ReadWram16(0x1b25);
  }
  uint32_t lower_bound, upper_bound;
  Dkc1PresentationCameraRange(&lower_bound, &upper_bound);
  const bool bounds_ready = Dkc1CameraRangeUsable(lower_bound, upper_bound);
  if (trace) trace->bounds_ready = bounds_ready;
  if (!bounds_ready)
    { s_ws_reject_site = 1650; return false; }

  const int keep_tiles = Dkc1VideoExtra() / 8 + 2;
  bool candidate_valid[2] = {false, false};
  uint32_t candidate_world_x[2] = {0, 0};
  uint32_t candidate_world_y[2] = {0, 0};
  uint32_t capture_world_x[2] = {0, 0};
  uint32_t capture_world_y[2] = {0, 0};
  for (int layer = 0; layer < 2; layer++) {
    const uint8_t bit = (uint8_t)(1u << layer);
    if (!(layer_mask & bit))
      continue;
    /* Unwrap the biased scroll around the biased camera: with wide margins
     * the bias alone can exceed half the 1024-pixel scroll period, and an
     * unbiased anchor would then resolve the wrong period. */
    /* A parallax plane is presented with its own hold offset (see
     * Dkc1LayerHoldBias), so its margins must be resolved with that same
     * offset or the cached margin slides against the rendered plane. */
    const int layer_bias =
        layer == terrain_layer
            ? presentation_bias
            : Dkc1PeekLayerHoldBias(layer, terrain_layer, presentation_bias);
    if (layer == terrain_layer) {
      const int64_t biased_camera_x = (int64_t)camera_x + presentation_bias;
      candidate_world_x[layer] = Dkc1VideoUnwrapPpuScroll(
          (uint16_t)(g_ppu->hScroll[layer] + presentation_bias),
          biased_camera_x > 0 ? (uint32_t)biased_camera_x : 0u);
      candidate_world_y[layer] = Dkc1VideoUnwrapPpuScroll(
          (uint16_t)g_ppu->vScroll[layer], camera_y);
    } else {
      const uint32_t anchor_x = s_ws_origin_valid[layer]
                                    ? s_ws_world_x[layer] : camera_x;
      const uint32_t anchor_y = s_ws_origin_valid[layer]
                                    ? s_ws_world_y[layer] : camera_y;
      candidate_world_x[layer] = Dkc1VideoUnwrapPpuScroll(
          (uint16_t)(g_ppu->hScroll[layer] + layer_bias), anchor_x);
      candidate_world_y[layer] = Dkc1VideoUnwrapPpuScroll(
          (uint16_t)g_ppu->vScroll[layer], anchor_y);
    }
    /* Presentation bias changes which world pixels the host displays; it
     * does not change the 256-pixel strip the cartridge populated in VRAM.
     * Resolve that authentic strip independently so stale rolling-map
     * headroom cannot be captured under shifted world coordinates. */
    const int64_t unbiased_x =
        (int64_t)candidate_world_x[layer] - layer_bias;
    capture_world_x[layer] = Dkc1VideoUnwrapPpuScroll(
        g_ppu->hScroll[layer], unbiased_x > 0 ? (uint32_t)unbiased_x : 0u);
    capture_world_y[layer] = Dkc1VideoUnwrapPpuScroll(
        g_ppu->vScroll[layer], candidate_world_y[layer]);
    candidate_valid[layer] = true;

    if (trace) {
      trace->world_valid[layer] = true;
      trace->world_x[layer] = candidate_world_x[layer];
      trace->world_y[layer] = candidate_world_y[layer];
    }
  }

  if (terrain_layer < 0 || terrain_layer >= 2 ||
      !candidate_valid[terrain_layer] || PPU_bigTiles(g_ppu, terrain_layer))
    { s_ws_reject_site = 1710; return false; }

  /* Phase 1 is read-only: score the native rolling tilemap before any call
   * into WsShadow or mutation of retained world origins. */
  const uint16_t ppu_map_base =
      (uint16_t)PPU_bgTilemapAdr(g_ppu, terrain_layer);
  const uint32_t wx = candidate_world_x[terrain_layer];
  const uint32_t wy = candidate_world_y[terrain_layer];
  /* Most scenes key the rolling map and PPU viewport to the same tile. Two
   * authored exceptions prove that neither coordinate source is universal:
   * underwater terrain follows the unwrapped PPU scroll, while vertical ice
   * rooms phase BG1VOFS by $0100 even though $81:8DFA still indexes the map
   * with Layer1X/Layer1Y. Score both cartridge-authentic coordinate systems
   * against the native ring. The winning tile delta is then applied only to
   * ROM decoding; shadow placement remains in presentation coordinates. */
  const uint32_t cartridge_ppu_x = capture_world_x[terrain_layer];
  const uint32_t cartridge_ppu_y = capture_world_y[terrain_layer];
  const uint32_t calibration_x[2] = {
      cartridge_ppu_x,
      camera_x,
  };
  const uint32_t calibration_y[2] = {
      cartridge_ppu_y,
      camera_y,
  };
  Dkc1LevelLayout best = kDkc1LayoutUnknown;
  uint8_t best_definition_bank = 0;
  int best_coordinate_source = 0;
  int best_matches = 0, best_decodable = 0;
  for (int candidate = kDkc1LayoutHorizontal;
       candidate <= kDkc1LayoutVertical; candidate++) {
    uint8_t banks[2];
    const int bank_count = Dkc1DefinitionBankCandidates(
        (Dkc1LevelLayout)candidate, map_bank,
        alternate_definition_bank, banks);
    int layout_matches = 0, layout_decodable = 0;
    for (int bank_index = 0; bank_index < bank_count; bank_index++) {
      for (int coordinate_source = 0; coordinate_source < 2;
           coordinate_source++) {
        int decodable = 0;
        const int matches = Dkc1CalibrateLayout(
            (Dkc1LevelLayout)candidate, ppu_map_base, map_bank,
            banks[bank_index], map_base, metatile_base,
            calibration_x[coordinate_source],
            calibration_y[coordinate_source], &decodable);
        if (matches > layout_matches) {
          layout_matches = matches;
          layout_decodable = decodable;
        }
        if (matches > best_matches) {
          best_matches = matches;
          best_decodable = decodable;
          best = (Dkc1LevelLayout)candidate;
          best_definition_bank = banks[bank_index];
          best_coordinate_source = coordinate_source;
        }
      }
    }
    if (trace) {
      const int index = candidate - kDkc1LayoutHorizontal;
      trace->calibration_matches[index] = layout_matches;
      trace->calibration_decodable[index] = layout_decodable;
    }
  }
  /* Decoder offsets describe an authored cartridge coordinate difference,
   * never a host presentation-camera shift.  Near a level edge `wx` includes
   * the up-to-43-pixel inward presentation bias.  Subtracting it here turned
   * that pixel bias into a -5/-6 tile ROM-map offset: the west margin became
   * blank and the east margin decoded unrelated jungle metatiles.  Compare
   * the selected cartridge source against the unbiased PPU source instead.
   * The shadow's `worldX + screenX` already accounts for the presentation
   * shift exactly, including its sub-tile phase. */
  /* Convert between the two cartridge-authentic pixel coordinates before
   * quantizing to tiles. This is a coordinate-domain rule, not a room
   * capability: independently truncating the absolute positions makes the
   * result depend on which side of an 8px boundary each source happens to
   * occupy. The signed delta remains zero for +/-4px camera smoothing, moves
   * only after a real five-pixel crossing, and preserves exact authored
   * phases such as +/-512px as +/-64 tiles. */
  const int64_t best_offset_x = Dkc1NearestTileDelta(
      calibration_x[best_coordinate_source], cartridge_ppu_x);
  const int64_t best_offset_y = Dkc1NearestTileDelta(
      calibration_y[best_coordinate_source], cartridge_ppu_y);
  const bool calibrated =
      best_decodable >= 64 && best_matches * 10 >= best_decodable * 7 &&
      best_offset_x >= INT8_MIN && best_offset_x <= INT8_MAX &&
      best_offset_y >= INT8_MIN && best_offset_y <= INT8_MAX;
  Dkc1LevelLayout accepted_layout = kDkc1LayoutUnknown;
  uint8_t accepted_definition_bank = 0;
  int8_t accepted_decode_tile_offset_x = 0;
  int8_t accepted_decode_tile_offset_y = 0;
  int next_grace = 0;
  bool stream_revalidated = false;
  if (calibrated) {
    accepted_layout = best;
    accepted_definition_bank = best_definition_bank;
    accepted_decode_tile_offset_x = (int8_t)best_offset_x;
    accepted_decode_tile_offset_y = (int8_t)best_offset_y;
    next_grace = 2;
    if (trace) trace->calibration_accepted = true;
  } else if (cartridge_stream_ready &&
             s_ws_layout != kDkc1LayoutUnknown) {
    /* The checksum-locked cartridge adapters observed a complete widened
     * rolling-map fill for this exact mode/level/entrance. Some levels (Snow
     * Barrel Blast is the concrete oracle) cannot remain ROM-decode
     * calibrated after forced blank lifts, even though the live 64-column
     * PPU map is complete. Keep capturing that authoritative streamed map
     * instead of widening with an inactive shadow or pillarboxing gameplay.
     * Do not ROM-prefill this path: the rejected decoder is not an oracle. */
    accepted_layout = s_ws_layout;
    accepted_definition_bank = s_ws_definition_bank;
    accepted_decode_tile_offset_x = s_ws_decode_tile_offset_x;
    accepted_decode_tile_offset_y = s_ws_decode_tile_offset_y;
    stream_revalidated = true;
    if (trace) trace->stream_revalidated = true;
  } else if (s_ws_layout != kDkc1LayoutUnknown && s_ws_layout_grace > 0) {
    /* Soft misses are tolerated only inside an unchanged hard identity and
     * only before the cartridge has proved a complete widened stream. Once
     * that proof exists, the live PPU map is stronger than a rejected ROM
     * decoder and must take precedence over this grace budget. */
    accepted_layout = s_ws_layout;
    accepted_definition_bank = s_ws_definition_bank;
    accepted_decode_tile_offset_x = s_ws_decode_tile_offset_x;
    accepted_decode_tile_offset_y = s_ws_decode_tile_offset_y;
    next_grace = s_ws_layout_grace - 1;
    if (trace) trace->grace_accepted = true;
  } else {
    if (cartridge_stream_ready &&
        s_ws_layout == kDkc1LayoutUnknown) {
      /* A complete column count is not enough to bootstrap a scene whose
       * ROM decoder still rejects the live ring. Bonus exits can execute the
       * widened initializer while VRAM contains a mixture of the outgoing
       * room and the returning level. Treat that proof as transitional and
       * let the first calibrated frame take the ROM-prefill cold path. The
       * stream-only escape hatch remains available after this identity has
       * established a real layout (Snow Barrel Blast is the oracle). */
      Dkc1VideoInvalidateStreamCoverage();
      if (stream_bootstrap_rejected)
        *stream_bootstrap_rejected = true;
    }
    { s_ws_reject_site = 1850; return false; }
  }

  uint32_t shadow_world_x[2] = {0, 0};
  uint32_t shadow_world_y[2] = {0, 0};
  /* An upward viewport can leave the finite cache even when every sampled
   * cartridge tile still calibrates. Rebuild that accepted frame immediately
   * under a new aligned origin; never carry keys from the old projection.
   * Keep this separate from soft calibration grace and unproven stream-only
   * scenes. The ordinary fail-closed path still owns those cases. */
  bool rebase = false;
  const bool allow_rebase = calibrated &&
      Dkc1WidescreenFeatureDefaultOn("DKC1_WS_SCROLL_REBASE");
  if (allow_rebase) {
    for (int layer = 0; layer < 2; layer++) {
      if (!candidate_valid[layer] || !s_ws_shadow_origin_valid[layer]) continue;
      if (!Dkc1ShadowWindowContains(
              s_ws_shadow_origin_x[layer], s_ws_shadow_origin_y[layer],
              candidate_world_x[layer], candidate_world_y[layer],
              capture_world_x[layer], capture_world_y[layer],
              Dkc1VideoExtra(), kWsShadowXTiles * 8u, kWsShadowYTiles * 8u)) {
        s_ws_shadow_origin_valid[layer] = false;
        rebase = true;
      }
    }
  }
  /* Select a stable cache window per layer only after calibration accepts
   * this frame. Terrain must cover the complete camera range; an independent
   * parallax plane is centered around its own coordinates so a low-Y sky can
   * coexist with high-Y terrain in vertical levels. */
  for (int layer = 0; layer < 2; layer++) {
    if (!candidate_valid[layer])
      continue;
    if (!s_ws_shadow_origin_valid[layer]) {
      const uint64_t x_left_pad = (uint64_t)Dkc1VideoExtra() + 8u;
      const uint64_t x_right_pad =
          (uint64_t)kDkc1VideoNativeWidth + Dkc1VideoExtra() + 8u;
      uint64_t min_x = candidate_world_x[layer];
      uint64_t max_x = candidate_world_x[layer];
      if (capture_world_x[layer] < min_x) min_x = capture_world_x[layer];
      if (capture_world_x[layer] > max_x) max_x = capture_world_x[layer];
      if (layer == terrain_layer) {
        if (lower_bound < min_x) min_x = lower_bound;
        if (upper_bound > max_x) max_x = upper_bound;
      }
      const uint64_t wanted_lo =
          min_x > x_left_pad ? min_x - x_left_pad : 0;
      const uint64_t wanted_hi = max_x + x_right_pad;
      const uint64_t capacity_x = (uint64_t)kWsShadowXTiles * 8u;
      if (wanted_hi - wanted_lo >= capacity_x)
        { s_ws_reject_site = 1900; return false; }
      uint64_t base_x = wanted_lo & ~UINT64_C(0x1ff);
      if (wanted_hi - base_x > capacity_x) {
        const uint64_t minimum_base = wanted_hi - capacity_x;
        base_x = (minimum_base + 0x1ffu) & ~UINT64_C(0x1ff);
        if (base_x > wanted_lo)
          { s_ws_reject_site = 1906; return false; }
      }
      uint64_t min_y = candidate_world_y[layer];
      if (capture_world_y[layer] < min_y) min_y = capture_world_y[layer];
      const uint64_t wanted_y = min_y > 8u ? min_y - 8u : 0;
      s_ws_shadow_origin_x[layer] = (uint32_t)base_x;
      s_ws_shadow_origin_y[layer] =
          (uint32_t)(wanted_y & ~UINT64_C(0xff));
      s_ws_shadow_origin_valid[layer] = true;
    }
    if (candidate_world_x[layer] < s_ws_shadow_origin_x[layer] ||
        candidate_world_y[layer] < s_ws_shadow_origin_y[layer] ||
        capture_world_x[layer] < s_ws_shadow_origin_x[layer] ||
        capture_world_y[layer] < s_ws_shadow_origin_y[layer])
      { s_ws_reject_site = 1920; return false; }
    shadow_world_x[layer] =
        candidate_world_x[layer] - s_ws_shadow_origin_x[layer];
    shadow_world_y[layer] =
        candidate_world_y[layer] - s_ws_shadow_origin_y[layer];
    const uint64_t last_x = (uint64_t)shadow_world_x[layer] +
                            kDkc1VideoNativeWidth + Dkc1VideoExtra() + 8u;
    const uint64_t last_y = (uint64_t)shadow_world_y[layer] +
                            kDkc1VideoHeight + 8u;
    const uint64_t capture_last_x =
        (uint64_t)(capture_world_x[layer] - s_ws_shadow_origin_x[layer]) +
        kDkc1VideoNativeWidth + 8u;
    const uint64_t capture_last_y =
        (uint64_t)(capture_world_y[layer] - s_ws_shadow_origin_y[layer]) +
        kDkc1VideoHeight + 8u;
    if (last_x >= (uint64_t)kWsShadowXTiles * 8u ||
        last_y >= (uint64_t)kWsShadowYTiles * 8u ||
        capture_last_x >= (uint64_t)kWsShadowXTiles * 8u ||
        capture_last_y >= (uint64_t)kWsShadowYTiles * 8u)
      { s_ws_reject_site = 1939; return false; }
  }
  if (trace) {
    memcpy(trace->shadow_origin_valid, s_ws_shadow_origin_valid,
           sizeof trace->shadow_origin_valid);
    memcpy(trace->shadow_origin_x, s_ws_shadow_origin_x,
           sizeof trace->shadow_origin_x);
    memcpy(trace->shadow_origin_y, s_ws_shadow_origin_y,
           sizeof trace->shadow_origin_y);
    memcpy(trace->shadow_local_x, shadow_world_x,
           sizeof trace->shadow_local_x);
    memcpy(trace->shadow_local_y, shadow_world_y,
           sizeof trace->shadow_local_y);
  }

  /* Phase 2 commits only an accepted frame. A rejected candidate cannot
   * capture tiles, move origins, or seed data that a later scene observes. */
  if (rebase) {
    s_ws_shadow_active = false;
    *cache_rebased = true;
    if (trace) trace->cache_rebase = true;
  }
  if (!s_ws_shadow_active) {
    if (trace) trace->cold_start = true;
    WsShadowReset();
    memset(s_ws_origin_valid, 0, sizeof s_ws_origin_valid);
    s_ws_shadow_active = true;
  }
  s_ws_layout = accepted_layout;
  s_ws_definition_bank = accepted_definition_bank;
  s_ws_decode_tile_offset_x = accepted_decode_tile_offset_x;
  s_ws_decode_tile_offset_y = accepted_decode_tile_offset_y;
  s_ws_layout_grace = next_grace;
  for (int layer = 0; layer < 2; layer++) {
    const uint8_t bit = (uint8_t)(1u << layer);
    if (!(layer_mask & bit)) {
      s_ws_origin_valid[layer] = false;
      continue;
    }
    s_ws_world_x[layer] = candidate_world_x[layer];
    s_ws_world_y[layer] = candidate_world_y[layer];
    s_ws_origin_valid[layer] = candidate_valid[layer];

    WsShadowSetWorld(layer, shadow_world_x[layer], shadow_world_y[layer]);
    WsShadowSetCaptureWorld(
        layer, capture_world_x[layer] - s_ws_shadow_origin_x[layer],
        capture_world_y[layer] - s_ws_shadow_origin_y[layer]);
    const int64_t presentation_delta =
        (int64_t)candidate_world_x[layer] - (int64_t)capture_world_x[layer];
    WsShadowSetNativeViewportInset(
        layer, presentation_delta < 0 ? (int)-presentation_delta : 0,
        presentation_delta > 0 ? (int)presentation_delta : 0);
    WsShadowSetScroll(layer, g_ppu->hScroll[layer], g_ppu->vScroll[layer]);
    WsShadowSetCaptureCols(layer, 0);
    WsShadowSetWestKeep(layer, keep_tiles);
    WsShadowSetEastKeep(layer, keep_tiles);
    /* Keep the default world-relative Y key (projected through the stable
     * per-layer origin above). RetainHistory switches the shared shadow to
     * viewport-relative rows; DKC1's ROM decoder fills authored world rows,
     * so enabling it made every margin lookup miss and exposed the
     * transparent fallback as a hard vertical cutoff. */
    WsShadowSetRespectGameWrites(layer, layer == terrain_layer ? 1 : 0);
    uint16_t blank_entry = 0;
    if (!PPU_bigTiles(g_ppu, layer))
      Dkc1VideoFindTransparent4bppTile(
          g_ppu->vram, 0x8000u,
          (uint16_t)PPU_bgTileAdr(g_ppu, layer), &blank_entry);
    const bool parallax_continuation =
        (layer == 1 && layer != terrain_layer &&
         PPU_bgTilemapWider(g_ppu, layer) != 0) ||
        Dkc1ForegroundLoopVerified(layer, terrain_layer, map_bank,
                                   accepted_definition_bank, map_base,
                                   metatile_base);
    /* BG2's second 32-column screen is authored parallax data. Keeping the
     * terrain-plane blank fallback here discarded that valid continuation;
     * the later edge-repeat policy then visibly copied the native left edge
     * into the right gutter. Give this known-wide parallax plane its own
     * explicit source class while terrain misses remain fail-visible. */
    WsShadowSetRawContinuation(layer, parallax_continuation);
    WsShadowSetBlankTile(layer,
                         parallax_continuation ? -1 : (int)blank_entry);
    /* Parallax backdrops are horizontally periodic; fold their margins to
     * the congruent native column instead of exposing unwritten map. */
    if (layer == 1 && layer != terrain_layer)
      WsShadowSetPeriodicFold(layer);
  }

  WsShadowFrame(g_ppu);
  if (rebase || (allow_rebase && (cartridge_ppu_y & 7u) == 7u)) {
    /* The water HDMA can move VOFS by one pixel during the visible frame.
     * At fine Y=7 its final line reaches the row after the generic 29-row
     * capture. Preserve the cartridge's native columns on that guard row,
     * including their partially visible edge tiles. These are live VRAM
     * entries, not extrapolated ROM art; normal margin prefill follows.
     * This is needed on ordinary fine-scroll crossings too, not only when
     * the cache rebases. Otherwise the last line can miss its edge tile
     * for one frame while every ROM-prefilled margin column is present. */
    const uint32_t guard_ty = (cartridge_ppu_y >> 3) + 29u;
    const uint32_t first_tx = cartridge_ppu_x >> 3;
    const uint32_t last_tx = (cartridge_ppu_x + 255u) >> 3;
    for (uint32_t tx = first_tx; tx <= last_tx; tx++) {
      const uint16_t tile = g_ppu->vram[
          Dkc1RollingMapWord(ppu_map_base, tx, guard_ty) & 0x7fffu];
      WsShadowCaptureTile(terrain_layer,
          tx - (s_ws_shadow_origin_x[terrain_layer] >> 3),
          guard_ty - (s_ws_shadow_origin_y[terrain_layer] >> 3), tile);
    }
  }
  if (trace) {
    trace->shadow_commit = true;
    trace->shadow_frame = true;
    trace->terrain_layer = terrain_layer;
  }

  if (cartridge_stream_ready) {
    /* The checksum-locked DKC adapters prove the rolling terrain map covers
     * the widened viewport, including columns west of the native scroll
     * origin. The generic viewport sweep can only grow eastward, so ingest
     * this proven live range explicitly by the same world-coordinate ring
     * mapping used by DKC's column streamer. This is captured cartridge data,
     * not a ROM-decoder prediction. */
    const uint32_t guard = 8u;
    const uint32_t left_px =
        wx > (uint32_t)Dkc1VideoExtra() + guard
            ? wx - (uint32_t)Dkc1VideoExtra() - guard : 0u;
    const uint32_t right_px =
        wx + kDkc1VideoNativeWidth + (uint32_t)Dkc1VideoExtra() + guard;
    const uint32_t top_px = wy > guard ? wy - guard : 0u;
    const uint32_t bottom_px = wy + kDkc1VideoHeight + guard;
    const uint32_t origin_tx = s_ws_shadow_origin_x[terrain_layer] >> 3;
    const uint32_t origin_ty = s_ws_shadow_origin_y[terrain_layer] >> 3;
    for (uint32_t wtx = left_px >> 3; wtx <= right_px >> 3; wtx++) {
      for (uint32_t wty = top_px >> 3; wty <= bottom_px >> 3; wty++) {
        if (wtx < origin_tx || wty < origin_ty)
          continue;
        const uint16_t entry =
            g_ppu->vram[Dkc1RollingMapWord(ppu_map_base, wtx, wty) & 0x7fffu];
        WsShadowCaptureTile(terrain_layer, wtx - origin_tx,
                            wty - origin_ty, entry);
      }
    }
  }

  /* Once the cartridge has proved and populated the complete widened
   * rolling map, the symmetric live capture above is authoritative on every
   * frame. Re-running the ROM margin refill after that point overwrote live
   * cells as their one-frame game-write cooldowns expired. Because DKC may
   * upload a row over several frames, that appeared as an 8px-at-a-time
   * wipe down a stationary margin even though WRAM/VRAM/OAM were unchanged.
   * Publish the live range and leave it intact; the decoder is only the
   * bootstrap source before stream coverage is proven. */
  if (cartridge_stream_ready || accepted_layout == kDkc1LayoutUnknown)
    return true;

  /* Prefill every rendered column outside the cartridge-authentic 256px
   * viewport, plus one guard tile for fine scroll. Near a level boundary the
   * host shifts presentation inward, so this includes part of destination
   * X=0..255; treating that area as native was the edge-map vertical-repeat
   * regression. */
  uint16_t blank_entry = 0;
  Dkc1VideoFindTransparent4bppTile(
      g_ppu->vram, 0x8000u,
      (uint16_t)PPU_bgTileAdr(g_ppu, terrain_layer), &blank_entry);
  /* Round the partial 43-pixel side margin up, then keep one complete guard
   * tile for fine scroll.  The old floor division seeded only six columns;
   * a nonzero scroll phase could sample the unseeded seventh column as the
   * thin black strip at the far-left edge. */
  const uint32_t guard = 8u;
  const uint32_t rendered_left_px =
      wx > (uint32_t)Dkc1VideoExtra() + guard
          ? wx - (uint32_t)Dkc1VideoExtra() - guard : 0u;
  const uint32_t rendered_right_px =
      wx + kDkc1VideoNativeWidth - 1u +
      (uint32_t)Dkc1VideoExtra() + guard;
  const uint32_t rendered_left_tx = rendered_left_px >> 3;
  const uint32_t rendered_right_tx = rendered_right_px >> 3;
  const uint32_t stock_left_tx = cartridge_ppu_x >> 3;
  const uint32_t stock_right_tx =
      (cartridge_ppu_x + kDkc1VideoNativeWidth - 1u) >> 3;
  const int left_margin_tiles =
      stock_left_tx > rendered_left_tx
          ? (int)(stock_left_tx - rendered_left_tx) : 0;
  const int right_margin_tiles =
      rendered_right_tx > stock_right_tx
          ? (int)(rendered_right_tx - stock_right_tx) : 0;
  const int margin_tiles = left_margin_tiles > right_margin_tiles
                               ? left_margin_tiles : right_margin_tiles;
  if (trace) {
    trace->prefill = true;
    trace->margin_tiles = margin_tiles;
  }
  const int visible_rows = (kDkc1VideoHeight >> 3) + 2;
  /* Some vertical rooms end their authored lateral wall at the stock view and
   * leave never-visible map cells transparent. Continue only boundaries that
   * pass Dkc1FindVerticalBoundarySource's structural proof. The rule is based
   * on layout and source topology, not a room allowlist, and remains confined
   * to host margin prefill; partial art and every native pixel are untouched. */
  const uint32_t native_edge_tile_x[2] = {
      stock_left_tx,
      stock_right_tx,
  };
  const uint16_t character_base =
      (uint16_t)PPU_bgTileAdr(g_ppu, terrain_layer);
  const bool wall_adjacency = accepted_layout == kDkc1LayoutVertical &&
      Dkc1WidescreenFeatureEnabled("DKC1_WS_WALL_ADJACENCY");
  Dkc1TerrainContext terrain_context = {
      .map_bank = map_bank, .definition_bank = accepted_definition_bank,
      .map_base = map_base, .metatile_base = metatile_base,
      .character_base = character_base};
  /* This narrow opt-in capability is bound to the verified map/definition
   * sources and complete two-column junction bytes. Other populated art is
   * never inferred to be disposable merely because it is in a margin. */
  const bool wall_seam_source = accepted_layout == kDkc1LayoutVertical &&
      map_bank == 0xe9 && accepted_definition_bank == 0xd0 &&
      map_base == 0 && metatile_base == 0 &&
      Dkc1WidescreenFeatureEnabled("DKC1_WS_WALL_SEAMS");
  const bool wall_seam = wall_seam_source &&
      Dkc1WallSeamSourceMatches(Dkc1TerrainReadCell, &terrain_context);
  const bool east_wall_seam = wall_seam_source &&
      Dkc1EastWallSeamSourceMatches(Dkc1TerrainReadCell, &terrain_context);
  const bool cove_wall_seam = wall_seam_source &&
      Dkc1CoveWallSourceMatches(Dkc1TerrainReadCell, &terrain_context);
  const bool cove_shaft_seam = wall_seam_source &&
      Dkc1CoveShaftSourceMatches(Dkc1TerrainReadCell, &terrain_context);
  Dkc1TerrainAdjacency adjacency;
  memset(&adjacency, 0, sizeof adjacency);
  bool adjacency_attempted = false;
  /* Rebuild from this frame's source each time: state load and animated
   * character changes cannot inherit a stale neighbor/fill cache. Only full
   * visible source rows and the published horizontal camera span contribute;
   * no whole-bank scan can borrow pairs from another embedded map. */
  const int64_t source_top = (int64_t)cartridge_ppu_y +
                             accepted_decode_tile_offset_y * 8;
  uint32_t range_lower, range_upper;
  Dkc1PresentationCameraRange(&range_lower, &range_upper);
  const int64_t source_left = (int64_t)range_lower +
                              accepted_decode_tile_offset_x * 8;
  const int64_t source_right = (int64_t)range_upper + 255 +
                               accepted_decode_tile_offset_x * 8;
  for (int side = 0; side < 2; side++) {
    const int side_margin_tiles =
        side == 0 ? left_margin_tiles : right_margin_tiles;
    for (int i = 0; i < side_margin_tiles; i++) {
      const int64_t signed_wtx =
          side == 0 ? (int64_t)stock_left_tx - 1 - i
                    : (int64_t)stock_right_tx + 1 + i;
      if (signed_wtx < 0)
        continue;
      const uint32_t wtx = (uint32_t)signed_wtx;
      const int64_t signed_decode_wtx =
          signed_wtx + accepted_decode_tile_offset_x;
      for (int row = -1; row < visible_rows; row++) {
        const int64_t signed_wty = (int64_t)(wy >> 3) + row;
        if (signed_wty < 0)
          continue;
        const uint32_t wty = (uint32_t)signed_wty;
        const int64_t signed_decode_wty =
            signed_wty + accepted_decode_tile_offset_y;
        uint16_t entry;
        if (signed_decode_wtx < 0 || signed_decode_wty < 0 ||
            !Dkc1VideoDecodeLevelTile(
                s_ws_layout, map_bank, accepted_definition_bank,
                map_base, metatile_base, (uint32_t)signed_decode_wtx,
                (uint32_t)signed_decode_wty, &entry))
          entry = blank_entry;
        const uint32_t target_metatile_x = wtx >> 2;
        const uint32_t native_edge_metatile_x =
            native_edge_tile_x[side] >> 2;
        const bool beyond_native_edge =
            side == 0 ? target_metatile_x < native_edge_metatile_x
                      : target_metatile_x > native_edge_metatile_x;
        const int64_t signed_decode_edge_wtx =
            (int64_t)native_edge_tile_x[side] +
            accepted_decode_tile_offset_x;
        if (beyond_native_edge && signed_decode_wtx >= 0 &&
            signed_decode_wty >= 0 && signed_decode_edge_wtx >= 0) {
          const uint32_t decode_metatile_x =
              (uint32_t)signed_decode_wtx >> 2;
          const uint32_t decode_metatile_y =
              (uint32_t)signed_decode_wty >> 2;
          const uint32_t decode_edge_metatile_x =
              (uint32_t)signed_decode_edge_wtx >> 2;
          uint32_t source_decode_metatile_x = 0;
          const bool boundary = wall_adjacency
              ? source_top >= 0 &&
                Dkc1TerrainSealedVoid(
                    Dkc1TerrainClassifyCell, &terrain_context, side == 1,
                    decode_metatile_x, decode_edge_metatile_x,
                    decode_metatile_y, (uint32_t)source_top >> 5) &&
                Dkc1TerrainWallSource(
                    Dkc1TerrainClassifyCell, &terrain_context, side == 1,
                    decode_metatile_x, decode_edge_metatile_x,
                    decode_metatile_y, &source_decode_metatile_x)
              : Dkc1FindVerticalBoundarySource(
                  s_ws_layout, map_bank, accepted_definition_bank, map_base,
                  metatile_base, side, decode_metatile_x,
                  decode_edge_metatile_x, decode_metatile_y, character_base,
                  &source_decode_metatile_x);
          if (boundary) {
            bool chained = false;
            if (wall_adjacency) {
              if (!adjacency_attempted) {
                adjacency_attempted = true;
                if (source_top >= 0 && source_left >= 0 &&
                    source_right < 2048) {
                  Dkc1TerrainBuildAdjacency(
                      &adjacency, Dkc1TerrainReadCell,
                      Dkc1TerrainClassifyCell, &terrain_context,
                      (uint32_t)source_left >> 5,
                      (uint32_t)source_right >> 5,
                      ((uint32_t)source_top + 31u) >> 5,
                      ((uint32_t)source_top + kDkc1VideoHeight) / 32u - 1u);
                }
              }
              uint16_t cell, next;
              const unsigned steps = side == 1
                  ? decode_metatile_x - source_decode_metatile_x
                  : source_decode_metatile_x - decode_metatile_x;
              chained = Dkc1TerrainReadCell(
                  &terrain_context, source_decode_metatile_x,
                  decode_metatile_y, &cell) &&
                  Dkc1TerrainContinue(&adjacency, cell, side == 1,
                                      steps, &next) &&
                  Dkc1VideoDecodeMetatileCell(
                      accepted_definition_bank, metatile_base, next,
                      (uint32_t)signed_decode_wtx & 3u,
                      (uint32_t)signed_decode_wty & 3u, &entry);
              if (chained && trace)
                trace->boundary_adjacency_tiles++;
            }
            const uint32_t source_decode_wtx =
                source_decode_metatile_x * 4u +
                ((uint32_t)signed_decode_wtx & 3u);
            if ((chained || (!wall_adjacency && Dkc1VideoDecodeLevelTile(
                    s_ws_layout, map_bank, accepted_definition_bank, map_base,
                    metatile_base, source_decode_wtx,
                    (uint32_t)signed_decode_wty, &entry))) && trace)
              trace->boundary_continuation_tiles++;
          }
        }
        if ((side == 0 ? wall_seam :
                (east_wall_seam || cove_wall_seam || cove_shaft_seam)) &&
            beyond_native_edge &&
            signed_decode_wtx >= 0 && signed_decode_wty >= 0 &&
            signed_decode_edge_wtx >= 0) {
          uint32_t donor_x = 28u, donor_y;
          bool found = side == 0 ? Dkc1WallSeamDonorRow(
                  (uint32_t)signed_decode_wtx >> 2,
                  (uint32_t)signed_decode_wty >> 2,
                  (uint32_t)signed_decode_edge_wtx >> 2, &donor_y)
              : east_wall_seam && Dkc1EastWallSeamDonor(
                  (uint32_t)signed_decode_wtx >> 2,
                  (uint32_t)signed_decode_wty >> 2,
                  (uint32_t)signed_decode_edge_wtx >> 2, &donor_x, &donor_y);
          if (!found && side == 1 && cove_wall_seam)
            found = Dkc1CoveWallDonorCell(
                (uint32_t)signed_decode_wtx >> 2,
                (uint32_t)signed_decode_wty >> 2,
                (uint32_t)signed_decode_edge_wtx >> 2, &donor_x, &donor_y);
          if (!found && side == 1 && cove_shaft_seam)
            found = Dkc1CoveShaftDonorCell(
                (uint32_t)signed_decode_wtx >> 2,
                (uint32_t)signed_decode_wty >> 2,
                (uint32_t)signed_decode_edge_wtx >> 2, &donor_x, &donor_y);
          if (found) {
            uint16_t donor;
            if (Dkc1TerrainReadCell(&terrain_context, donor_x, donor_y, &donor) &&
                Dkc1VideoDecodeMetatileCell(
                    accepted_definition_bank, metatile_base, donor,
                    (uint32_t)signed_decode_wtx & 3u,
                    (uint32_t)signed_decode_wty & 3u, &entry) && trace)
              trace->wall_seam_tiles++;
          }
        }
        const uint32_t origin_tx =
            s_ws_shadow_origin_x[terrain_layer] >> 3;
        const uint32_t origin_ty =
            s_ws_shadow_origin_y[terrain_layer] >> 3;
        if (wtx >= origin_tx && wty >= origin_ty)
          WsShadowForceTile(terrain_layer, wtx - origin_tx,
                            wty - origin_ty, entry);
      }
    }
  }
  return true;
}

static bool Dkc1DebugForceWidescreenFallback(void) {
  /* Deterministic regression injector. Unset by default and presentation-
   * only: the exact absolute SNES frame is centered over black as though
   * calibration rejected it. This exercises actor lifecycle continuity
   * across a soft fallback without modifying cartridge state. */
  const char *setting = Dkc1FrameEnv("DKC1_WS_FORCE_FALLBACK_FRAME");
  if (!setting || !*setting)
    { s_ws_reject_site = 2328; return false; }
  char *end = NULL;
  const long requested = strtol(setting, &end, 0);
  return end && *end == '\0' && requested >= 0 &&
         requested == snes_frame_counter;
}

/* Parallax-aware presentation bias. While the view is held at a level wall,
 * the presentation bias cancels the camera's travel for the terrain layer.
 * A parallax plane scrolls at its own fraction of that travel, so it needs
 * the same fraction of the bias or it slides the other way while the
 * terrain stands still. The fraction is measured per layer and scanline
 * (HDMA bands differ) from the cartridge's own scroll deltas. */
enum { kDkc1ParallaxLines = 225 };
static uint16_t s_parallax_prev[4][kDkc1ParallaxLines];
static bool s_parallax_prev_valid[kDkc1ParallaxLines];
static float s_parallax_layer_sum[4][kDkc1ParallaxLines];
static float s_parallax_terrain_sum[4][kDkc1ParallaxLines];
/* A plane's own speed: how far it scrolls per frame while the camera rests
 * (Ropey Rampage's rain moves 8 pixels a frame on top of the camera). While
 * the view is held at a wall the presented camera stands still, so every
 * plane should show exactly that motion and nothing of the camera's. */
static float s_parallax_self[4][kDkc1ParallaxLines];
/* Frames since the terrain last scrolled a little (a camera move, not a
 * load or warp jump). */
static uint16_t s_terrain_still[kDkc1ParallaxLines];
/* The scene the measurements belong to, and the measured ratio each plane
 * starts from before the camera has moved there (see
 * dkc1_parallax_table.h): a level that begins at a wall pins its planes on
 * the first frame, when nothing has been measured yet. */
static bool s_parallax_scene_valid;
static uint16_t s_parallax_scene_level;
static uint64_t s_parallax_scene_source;
static int s_parallax_scene_terrain;
static float s_parallax_seed[4][kDkc1ParallaxLines];
static bool s_parallax_seed_known[4][kDkc1ParallaxLines];

#include "dkc1_parallax_table.h"

/* The table leaves out a line whose samples did not agree on one ratio.
 * Misty Mine's fog (BG2) is one plane moving at about 1.47 times the
 * terrain, but the cartridge scrolls it in 4-line HDMA bands with a small
 * wobble that alternates between bands, so every other band failed that
 * test and was measured by the session instead, from a 0.5 seed: each band
 * then got its own offset and the fog was drawn as horizontal stripes. A
 * missing line whose nearest measured lines of the same plane, above and
 * below and at most 8 lines away, agree within one sixteenth takes their
 * ratio; at the top or bottom of the screen the nearest measured line
 * within 4 lines is enough. A plane with real depth bands has neighbours
 * that differ and is left as it was. In the current table only Misty Mine's
 * fog has such gaps. */
static void Dkc1FillParallaxGaps(void) {
  enum { kGap = 8, kEdgeGap = 4 };
  /* DKC1_PARALLAX_GAP_FILL=0: rollback and A/B switch. */
  const char *fill = getenv("DKC1_PARALLAX_GAP_FILL");
  if (fill && fill[0] == '0') return;
  for (int layer = 0; layer < 4; layer++) {
    const bool *known = s_parallax_seed_known[layer];
    bool filled[kDkc1ParallaxLines] = {false};
    for (int line = 0; line < kDkc1ParallaxLines; line++) {
      if (known[line]) continue;
      /* Nearest measured lines above and below (any distance). */
      int up = -1, down = -1;
      for (int l = line - 1; l >= 0 && up < 0; l--)
        if (known[l]) up = l;
      for (int l = line + 1; l < kDkc1ParallaxLines && down < 0; l++)
        if (known[l]) down = l;
      float ratio;
      if (up >= 0 && down >= 0) {
        if (line - up > kGap || down - line > kGap) continue;
        const float a = s_parallax_seed[layer][up];
        const float b = s_parallax_seed[layer][down];
        if (fabsf(a - b) > 1.0f / 16.0f + 1e-4f) continue;
        ratio = line - up <= down - line ? a : b;
      } else if (up >= 0 && line - up <= kEdgeGap) {
        ratio = s_parallax_seed[layer][up];
      } else if (down >= 0 && down - line <= kEdgeGap) {
        ratio = s_parallax_seed[layer][down];
      } else {
        continue;
      }
      s_parallax_seed[layer][line] = ratio;
      filled[line] = true;
    }
    for (int line = 0; line < kDkc1ParallaxLines; line++)
      if (filled[line]) s_parallax_seed_known[layer][line] = true;
  }
}

static void Dkc1ParallaxEnterScene(int terrain) {
  const uint16_t level = Dkc1ReadWram16(0x0030);
  const uint64_t source = Dkc1LevelSourceSignature();
  if (s_parallax_scene_valid && s_parallax_scene_level == level &&
      s_parallax_scene_source == source &&
      s_parallax_scene_terrain == terrain)
    return;
  s_parallax_scene_valid = true;
  s_parallax_scene_level = level;
  s_parallax_scene_source = source;
  s_parallax_scene_terrain = terrain;
  memset(s_parallax_layer_sum, 0, sizeof s_parallax_layer_sum);
  memset(s_parallax_terrain_sum, 0, sizeof s_parallax_terrain_sum);
  memset(s_parallax_self, 0, sizeof s_parallax_self);
  memset(s_parallax_seed_known, 0, sizeof s_parallax_seed_known);
  for (int layer = 0; layer < 4; layer++)
    for (int line = 0; line < kDkc1ParallaxLines; line++)
      s_parallax_seed[layer][line] = layer == terrain ? 1.0f : 0.5f;
  for (size_t i = 0; i < sizeof kDkc1ParallaxTable / sizeof *kDkc1ParallaxTable;
       i++) {
    const Dkc1ParallaxBand *band = &kDkc1ParallaxTable[i];
    if (band->level != level || band->source != source ||
        band->terrain != terrain || band->layer >= 4)
      continue;
    for (int line = band->first_line;
         line <= band->last_line && line < kDkc1ParallaxLines; line++) {
      s_parallax_seed[band->layer][line] = (float)band->ratio16 / 16.0f;
      s_parallax_seed_known[band->layer][line] = true;
    }
  }
  Dkc1FillParallaxGaps();
}

static int Dkc1ScrollDelta(uint16_t now, uint16_t before) {
  int delta = (int)((now - before) & 0x3ffu);
  return delta >= 0x200 ? delta - 0x400 : delta;
}

/* A scroll difference within one period of the plane: a 32-column plane
 * repeats every 256 pixels, and DKC wraps such planes' scroll (the rain's
 * 302 is followed by 55), which is a 9-pixel step, not a 247-pixel jump. */
static int Dkc1PlaneDelta(int layer, uint16_t now, uint16_t before) {
  const unsigned period = (g_ppu->bgXsc[layer] & 1u) ? 512u : 256u;
  int delta = (int)((unsigned)(now - before) & (period - 1u));
  return delta >= (int)(period / 2u) ? delta - (int)period : delta;
}

static void Dkc1TrackLayerParallax(int line, int terrain, bool active) {
  if (!active) {
    s_parallax_prev_valid[line] = false;
    return;
  }
  if (line == 0) Dkc1ParallaxEnterScene(terrain);
  if (!s_parallax_prev_valid[line])
    s_terrain_still[line] = 0xffff;
  if (s_parallax_prev_valid[line]) {
    const int dt = Dkc1ScrollDelta(g_ppu->hScroll[terrain],
                                   s_parallax_prev[terrain][line]);
    if (dt == 0) {
      if (s_terrain_still[line] < 0xffff) s_terrain_still[line]++;
    } else if (dt > -64 && dt < 64) {
      s_terrain_still[line] = 0;
    }
    if (dt > -64 && dt < 64) {
      /* Half a second after the camera stops, any motion left is the
       * plane's own, not a parallax plane catching up. */
      for (int layer = 0; layer < 4 && dt == 0 && s_terrain_still[line] > 30;
           layer++) {
        const int dl = Dkc1PlaneDelta(layer, g_ppu->hScroll[layer],
                                      s_parallax_prev[layer][line]);
        if (layer != terrain && dl > -32 && dl < 32)
          /* A running mean: a bobbing plane (Platform Perils' lower
           * band steps -1, 0, +1) has no drift, only wobble. */
          s_parallax_self[layer][line] =
              s_parallax_self[layer][line] * 0.9f + (float)dl * 0.1f;
      }
    }
    if (dt != 0 && dt > -64 && dt < 64) {
      /* Accumulate in the direction of travel so the denominator only grows,
       * and drop samples where a plane jumped (HDMA band or tile rebase)
       * rather than scrolled. */
      const int sign = dt > 0 ? 1 : -1;
      const int adt = dt * sign;
      for (int layer = 0; layer < 4; layer++) {
        /* Foreground planes run faster than the terrain (Gang-Plank
         * Galleon's rigging moves twice as far), and a plane's own drift is
         * not camera motion. */
        const float dl = ((float)Dkc1PlaneDelta(
                              layer, g_ppu->hScroll[layer],
                              s_parallax_prev[layer][line]) -
                          s_parallax_self[layer][line]) * (float)sign;
        if (adt > 8 || dl < -1.5f || dl > (float)adt * 2.5f + 1.5f)
          continue;
        s_parallax_layer_sum[layer][line] =
            s_parallax_layer_sum[layer][line] * 0.95f + dl;
        s_parallax_terrain_sum[layer][line] =
            s_parallax_terrain_sum[layer][line] * 0.95f + (float)adt;
      }
    }
  }
  for (int layer = 0; layer < 4; layer++)
    s_parallax_prev[layer][line] = g_ppu->hScroll[layer];
  s_parallax_prev_valid[line] = true;
}

/* While the view is held at a wall the presented camera does not move, so a
 * background plane should not move either. Recomputing ratio*bias every frame
 * rounds differently from the cartridge's own integer parallax steps and
 * makes the plane tremble, so instead each plane is pinned to the position it
 * had when the hold began (the parallax estimate only seeds that first
 * offset). On release the leftover offset eases out over a few frames rather
 * than snapping. */
static bool s_hold_active[kDkc1ParallaxLines];
static uint16_t s_hold_scroll[4][kDkc1ParallaxLines];
static float s_hold_ease[4][kDkc1ParallaxLines];
static uint16_t s_hold_prev[4][kDkc1ParallaxLines];
static float s_hold_owed[4][kDkc1ParallaxLines];
static int s_hold_prev_bias[kDkc1ParallaxLines];

static int Dkc1EstimateParallaxBias(int line, int layer, int bias);
static float Dkc1ParallaxRatio(int line, int layer);

static void Dkc1ResetLayerHold(void) {
  memset(s_hold_active, 0, sizeof(s_hold_active));
  memset(s_hold_ease, 0, sizeof(s_hold_ease));
}

/* Move each held plane's pin by the part of this frame's step that is not
 * the camera's. Planes that leapt instead of scrolling are re-pinned to
 * their parallax share of the bias. */
static void Dkc1AdvanceHoldPins(int line, int terrain, int bias,
                                bool jumped[4]) {
  const int terrain_step = Dkc1ScrollDelta(g_ppu->hScroll[terrain],
                                           s_hold_prev[terrain][line]);
  /* While held the bias absorbs the camera exactly. A change it does not
   * explain (the terrain re-pinned after a respawn, or the first real
   * frame after a level's loading frames) moves the terrain, so every
   * plane moves by its share of it too. */
  const int unexplained = bias - s_hold_prev_bias[line] + terrain_step;
  s_hold_prev_bias[line] = bias;
  for (int layer = 0; layer < 4; layer++) jumped[layer] = false;
  for (int layer = 0; layer < 4; layer++) {
    if (layer == terrain) continue;
    /* The plane leapt this frame (level load, HDMA band or tile rebase)
     * instead of scrolling: re-pin it below rather than dragging the old
     * position back over many frames. */
    const int step = Dkc1PlaneDelta(layer, g_ppu->hScroll[layer],
                                    s_hold_prev[layer][line]);
    if (step - terrain_step > 32 || step - terrain_step < -32) {
      jumped[layer] = true;
      continue;
    }
    /* Split the plane's step into the camera's share, which a held view
     * must cancel, and the rest (its own drift, catching up with a
     * stopped camera), which it keeps. The camera's share is r*dt
     * rounded to the neighbouring integer nearer the step the cartridge
     * actually made, with the rounding owed carried to the next frame:
     * the cartridge's own integer parallax steps then cancel exactly,
     * so the plane neither trembles nor creeps, and a plane whose own
     * motion varies (rain gusts) keeps every frame of it. */
    const float ratio = Dkc1ParallaxRatio(line, layer);
    const float exact = ratio * (float)terrain_step +
                        s_hold_owed[layer][line];
    const int lo = (int)floorf(exact);
    const int target = step - (int)lroundf(s_parallax_self[layer][line]);
    const int camera = abs(target - lo) <= abs(target - (lo + 1)) ? lo
                                                                   : lo + 1;
    float owed = exact - (float)camera;
    if (owed > 1.5f) owed = 1.5f;
    if (owed < -1.5f) owed = -1.5f;
    s_hold_owed[layer][line] = owed;
    s_hold_scroll[layer][line] =
        (uint16_t)(s_hold_scroll[layer][line] + step - camera);
    if (unexplained != 0)
      s_hold_scroll[layer][line] = (uint16_t)(
          s_hold_scroll[layer][line] +
          (int)lroundf(ratio * (float)unexplained));
  }
  for (int layer = 0; layer < 4; layer++) {
    s_hold_prev[layer][line] = g_ppu->hScroll[layer];
    if (jumped[layer])
      s_hold_scroll[layer][line] = (uint16_t)(
          g_ppu->hScroll[layer] + Dkc1EstimateParallaxBias(line, layer, bias));
  }
}

/* Called once per line before the bias is applied; fills out[4]. */
static void Dkc1LayerHoldBias(int line, int terrain, int bias, int out[4]) {
  if (s_terrain_hold_active) {
    if (!s_hold_active[line]) {
      for (int layer = 0; layer < 4; layer++) {
        const int b = layer == terrain
                          ? bias
                          : Dkc1EstimateParallaxBias(line, layer, bias) +
                                (int)(s_hold_ease[layer][line] +
                                      (s_hold_ease[layer][line] < 0 ? -0.5f
                                                                    : 0.5f));
        s_hold_scroll[layer][line] =
            (uint16_t)(g_ppu->hScroll[layer] + b);
        s_hold_ease[layer][line] = 0.0f;
        s_hold_owed[layer][line] = 0.0f;
      }
      s_hold_active[line] = true;
      s_hold_prev_bias[line] = bias;
      for (int layer = 0; layer < 4; layer++)
        s_hold_prev[layer][line] = g_ppu->hScroll[layer];
    }
    bool jumped[4];
    Dkc1AdvanceHoldPins(line, terrain, bias, jumped);
    for (int layer = 0; layer < 4; layer++) {
      if (layer == terrain) {
        out[layer] = bias;
        continue;
      }
      out[layer] = Dkc1PlaneDelta(layer, s_hold_scroll[layer][line],
                                  g_ppu->hScroll[layer]);
    }
    return;
  }
  /* The release frame still moves the pins by this frame's own motion.
   * Outside a hold each plane follows its share of the terrain's offset
   * (which itself eases out after a hold); only what the pin held beyond
   * that share eases out separately, so a plane never changes speed
   * against the terrain when the hold lets go. */
  if (s_hold_active[line]) {
    bool jumped[4];
    Dkc1AdvanceHoldPins(line, terrain, bias, jumped);
  }
  for (int layer = 0; layer < 4; layer++) {
    if (layer == terrain) {
      out[layer] = bias;
      continue;
    }
    const float share = (float)bias * Dkc1ParallaxRatio(line, layer);
    if (s_hold_active[line])
      s_hold_ease[layer][line] =
          (float)Dkc1PlaneDelta(layer, s_hold_scroll[layer][line],
                                g_ppu->hScroll[layer]) - share;
    const float e = s_hold_ease[layer][line];
    out[layer] = Dkc1RoundEase(share + e);
    s_hold_ease[layer][line] = Dkc1DecayEase(e);
  }
  s_hold_active[line] = false;
}

/* The offset Dkc1LayerHoldBias will give a plane on line 0 this frame,
 * without changing any hold state. */
static int Dkc1PeekLayerHoldBias(int layer, int terrain, int bias) {
  if (layer == terrain || layer < 0 || layer >= 4)
    return bias;
  /* Held, or the release frame: the pinned plane's offset. */
  if (s_hold_active[0])
    return Dkc1PlaneDelta(layer, s_hold_scroll[layer][0],
                          g_ppu->hScroll[layer]);
  return Dkc1RoundEase((float)bias * Dkc1ParallaxRatio(0, layer) +
                       s_hold_ease[layer][0]);
}

/* Diagnostic, default-off: DKC1_WS_LAYER_BIAS_LOG=path writes one line per
 * widened frame with each plane's line-0 scroll and the presentation offset
 * the host adds to it, so a plane's on-screen motion (scroll + offset) can be
 * checked frame by frame. Presentation-only; never touches emulation. */
static void Dkc1LogLayerBias(int line, int terrain, int bias,
                             const int out[4]) {
  static FILE *log;
  static bool opened, all_lines;
  if (!opened) {
    opened = true;
    const char *path = getenv("DKC1_WS_LAYER_BIAS_LOG");
    if (path && *path) log = fopen(path, "w");
    const char *lines = getenv("DKC1_WS_LAYER_BIAS_LINES");
    all_lines = lines && lines[0] == '1';
  }
  if (!log || (line != 0 && !all_lines)) return;
  if (all_lines && line == 0)
    fprintf(log, "K %d %u %llx\n", snes_frame_counter,
            (unsigned)Dkc1ReadWram16(0x0030),
            (unsigned long long)Dkc1LevelSourceSignature());
  if (all_lines)
    fprintf(log, "%d L%d t%d b%d", snes_frame_counter, line, terrain, bias);
  else
    fprintf(log, "%d t%d b%d", snes_frame_counter, terrain, bias);
  for (int layer = 0; layer < 4; layer++)
    fprintf(log, " %u%+d", (unsigned)g_ppu->hScroll[layer], out[layer]);
  fputc('\n', log);
  fflush(log);
}

static float Dkc1ParallaxRatio(int line, int layer) {
  /* Start from the plane's measured ratio for this scene, weighted like two
   * pixels of camera travel, so the very first frame of motion is steady
   * while this session's own measurement takes over almost at once. */
  const int seed_line = line < kDkc1ParallaxLines ? line : 0;
  /* A ratio measured offline over a whole level (consistent on every
   * sample) beats this session's few, possibly respawn-skewed samples. */
  if (s_parallax_seed_known[layer][seed_line])
    return s_parallax_seed[layer][seed_line];
  const float t = s_parallax_terrain_sum[layer][line] + 2.0f;
  float ratio = (s_parallax_layer_sum[layer][line] +
                 2.0f * s_parallax_seed[layer][seed_line]) / t;
  if (ratio < 0.0f) ratio = 0.0f;
  if (ratio > 4.0f) ratio = 4.0f;
  return ratio;
}

static int Dkc1EstimateParallaxBias(int line, int layer, int bias) {
  const float scaled = (float)bias * Dkc1ParallaxRatio(line, layer);
  return (int)(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);
}

/* Ambient side bars for centered fixed screens: average the 48 columns next
 * to each edge of the authentic picture into 8x8 cells, blur them, and
 * stretch them outward, darkening with distance. Nothing from the picture
 * is legible (no mirrored signs), only its colours continue. */
static void Dkc1FillPillarbox(void) {
  enum { kCell = 8, kCols = 6, kRows = kDkc1VideoHeight / kCell };
  const int extra = Dkc1VideoExtra();
  if (extra <= 0 || !g_ppu->renderBuffer) return;
  uint8_t *const buf = g_ppu->renderBuffer;
  const size_t pitch = g_ppu->renderPitch;
  static float grid[kRows][kCols][3], tmp[kRows][kCols][3];
  for (int side = 0; side < 2; side++) {
    for (int r = 0; r < kRows; r++)
      for (int c = 0; c < kCols; c++) {
        const int x0 = side == 0 ? extra + c * kCell
                                 : extra + kDkc1VideoNativeWidth - (c + 1) * kCell;
        float sum[3] = {0, 0, 0};
        for (int y = r * kCell; y < (r + 1) * kCell; y++) {
          const uint32_t *row = (const uint32_t *)(buf + (size_t)y * pitch);
          for (int x = x0; x < x0 + kCell; x++) {
            const uint32_t p = row[x];
            sum[0] += (float)((p >> 16) & 255);
            sum[1] += (float)((p >> 8) & 255);
            sum[2] += (float)(p & 255);
          }
        }
        for (int k = 0; k < 3; k++) grid[r][c][k] = sum[k] / (kCell * kCell);
      }
    for (int pass = 0; pass < 3; pass++) {
      for (int r = 0; r < kRows; r++)
        for (int c = 0; c < kCols; c++)
          for (int k = 0; k < 3; k++) {
            float s = 0;
            int n = 0;
            for (int dr = -1; dr <= 1; dr++)
              for (int dc = -1; dc <= 1; dc++) {
                const int rr = r + dr, cc = c + dc;
                if (rr < 0 || rr >= kRows || cc < 0 || cc >= kCols) continue;
                s += grid[rr][cc][k];
                n++;
              }
            tmp[r][c][k] = s / (float)n;
          }
      memcpy(grid, tmp, sizeof grid);
    }
    for (int y = 0; y < kDkc1VideoHeight; y++) {
      float fy = ((float)y + 0.5f) / kCell - 0.5f;
      if (fy < 0) fy = 0;
      if (fy > kRows - 1) fy = kRows - 1;
      const int r0 = (int)fy, r1 = r0 + 1 < kRows ? r0 + 1 : r0;
      const float ty = fy - (float)r0;
      uint32_t *row = (uint32_t *)(buf + (size_t)y * pitch);
      for (int d = 1; d <= extra; d++) {
        const float u = (float)d / (float)extra;
        const float fc = u * (kCols - 1);
        const int c0 = (int)fc, c1 = c0 + 1 < kCols ? c0 + 1 : c0;
        const float tx = fc - (float)c0;
        const float shade = 0.78f - 0.43f * u;
        uint32_t out = 0;
        for (int k = 0; k < 3; k++) {
          const float top = grid[r0][c0][k] * (1 - tx) + grid[r0][c1][k] * tx;
          const float bot = grid[r1][c0][k] * (1 - tx) + grid[r1][c1][k] * tx;
          float v = (top * (1 - ty) + bot * ty) * shade;
          if (v > 255) v = 255;
          out |= (uint32_t)v << (16 - 8 * k);
        }
        const int x = side == 0 ? extra - d : extra + kDkc1VideoNativeWidth - 1 + d;
        row[x] = (row[x] & 0xff000000u) | out;
      }
    }
  }
}

void Dkc1DrawPpuFrame(void) {
  /* Aspect changes are presentation-only, but retained shadow coordinates
   * are sized around the active side extent. A 16:9 <-> 16:10 switch must
   * cold-start that host history before the next emulated frame; cartridge
   * WRAM, VRAM, OAM, camera, and bounds remain untouched. */
  const int presentation_extra = Dkc1VideoExtra();
  if (s_ws_last_presentation_extra != presentation_extra) {
    Dkc1ResetWidescreenShadow();
    s_ws_last_presentation_extra = presentation_extra;
  }

  SimpleHdma channels[8];
  bool active[8] = {false};
  Dkc1WsTraceFrame trace;
  memset(&trace, 0, sizeof trace);
  trace.frame = snes_frame_counter;
  trace.terrain_layer = -1;
  trace.prepare_bgmode = g_ppu->bgmode;
  trace.prepare_inidisp = g_ppu->inidisp;
  trace.prepare_main_layers = g_ppu->screenEnabled[0];
  trace.prepare_sub_layers = g_ppu->screenEnabled[1];
  memcpy(trace.prepare_bgsc, g_ppu->bgXsc, sizeof trace.prepare_bgsc);
  memcpy(trace.prepare_hscroll, g_ppu->hScroll, sizeof trace.prepare_hscroll);
  memcpy(trace.prepare_vscroll, g_ppu->vScroll, sizeof trace.prepare_vscroll);
  const bool trace_enabled = Dkc1WsTraceEnabled();
  if (trace_enabled) {
    WsShadowGetMarginStats(0, &trace.shadow_before[0]);
    WsShadowGetMarginStats(1, &trace.shadow_before[1]);
  }

  /* Widescreen is host-only presentation policy, reapplied every frame. */
  trace.presentation_features =
      (Dkc1WidescreenFeatureDefaultOn("DKC1_WS_PIXEL_BOUNDARIES")
           ? kWsShadowPixelBoundaries : 0u) |
      (Dkc1WidescreenFeatureDefaultOn("DKC1_WS_LIVE_SCROLL")
           ? kWsShadowLiveScroll : 0u) |
      (Dkc1WidescreenFeatureEnabled("DKC1_WS_WALL_ADJACENCY") ? 4u : 0u) |
      (Dkc1WidescreenFeatureDefaultOn("DKC1_WS_SCROLL_REBASE") ? 8u : 0u) |
      (Dkc1WidescreenFeatureEnabled("DKC1_WS_WALL_SEAMS") ? 16u : 0u);
  WsShadowSetPresentationPolicy(trace.presentation_features);
  uint8_t wide_layer_mask =
      Dkc1VideoIsWidescreen()
          ? Dkc1VideoPpuWideLayerMask(g_ppu->bgmode, g_ppu->bgXsc,
                                      g_ppu->screenEnabled[0],
                                      g_ppu->screenEnabled[1])
          : 0;
  /* A Mode-1/64-column register shape is necessary but not sufficient:
   * logos and fixed screens can temporarily retain the same PPU shape. Build
   * and calibrate the world-keyed shadow first, then widen only a proven
   * level layout. This prevents stale gameplay/logo data in the margins. */
  int presentation_bias =
      wide_layer_mask != 0 ? Dkc1WidescreenPresentationBias() : 0;
  if (wide_layer_mask != 0) {
    int hold_terrain = Dkc1VideoTerrainLayer(wide_layer_mask, g_ppu->bgXsc,
                                             Dkc1ReadWram16(0x1b13));
    if (hold_terrain < 0)
      hold_terrain = 0;
    presentation_bias = Dkc1StabilizeTerrainBias(
        presentation_bias, g_ppu->hScroll[hold_terrain]);
  } else {
    Dkc1ResetTerrainHold();
  }
  Dkc1EdgePresentation edge;
  Dkc1WidescreenPresentation(&edge);
  const Dkc1EdgePolicy edge_policy = Dkc1VideoGetEdgePolicy();
  trace.wide_layer_mask = wide_layer_mask;
  trace.presentation_bias = presentation_bias;
  trace.edge_policy = edge_policy;
  trace.margin_left = edge.left;
  trace.margin_right = edge.right;
  const bool debug_forced_fallback =
      wide_layer_mask != 0 && Dkc1DebugForceWidescreenFallback();
  trace.debug_forced_fallback = debug_forced_fallback;
  const bool cartridge_stream_ready =
      wide_layer_mask != 0 && !debug_forced_fallback &&
      Dkc1VideoCartridgeTerrainReady(g_ram);
  bool stream_bootstrap_rejected = false;
  bool cache_rebased = false;
  const bool shadow_world_ready =
      wide_layer_mask != 0 && !debug_forced_fallback &&
      Dkc1PrepareWidescreenShadow(wide_layer_mask, presentation_bias,
                                  cartridge_stream_ready,
                                  &stream_bootstrap_rejected, &cache_rebased,
                                  trace_enabled ? &trace : NULL);
  Dkc1VideoGetStreamCoverageStats(&trace.stream_coverage);
  const bool extend_world = shadow_world_ready;
  trace.cartridge_stream_ready = cartridge_stream_ready;
  if (trace_enabled) {
    trace.selected_layout = s_ws_layout;
    trace.selected_definition_bank = s_ws_definition_bank;
    trace.decode_tile_offset_x = s_ws_decode_tile_offset_x;
    trace.decode_tile_offset_y = s_ws_decode_tile_offset_y;
    trace.layout_grace = s_ws_layout_grace;
  }
  /* These PPU policies are host presentation state, not cartridge state.
   * Reset them every frame so a prior 64-column BG3 scene cannot leak into a
   * bounded BG3 HUD/logo scene. */
  PpuSetWidescreenLayerMask(g_ppu, 0);
  PpuSetWidescreenBg3Widen(g_ppu, 0);
  if (extend_world) {
    Dkc1VideoSetPresentationBias(presentation_bias);
    PpuSetExtraSpace(g_ppu, (uint16_t)Dkc1VideoExtra());
    /* Under bars a side whose margin would run past the authored level is
     * clamped; the other policies keep both margins. */
    PpuSetExtraSideSpace(g_ppu, edge.left, edge.right,
                         g_ppu->extraBottomCur);
    PpuSetWidescreenPresentationXBias(g_ppu, presentation_bias);
    /* Repeat only enabled background planes that cannot address a second
     * tilemap screen.  The terrain-shadow mask intentionally covers only
     * BG1/BG2, so using its inverse here incorrectly repeated a physically
     * 64-column BG3 in Jungle Hijinxs Bonus 1.  Size each enabled plane from
     * its own BGxSC register: bounded 32-column overlays still repeat, while
     * 64-column BG2/BG3 expose their authored continuation. */
    uint8_t enabled = (uint8_t)((g_ppu->screenEnabled[0] |
                                 g_ppu->screenEnabled[1]) & 0x07u);
    uint8_t repeat_mask = 0;
    uint8_t physical_wide_mask = 0;
    for (int layer = 0; layer < 3; layer++) {
      const uint8_t bit = (uint8_t)(1u << layer);
      if (!(enabled & bit))
        continue;
      /* A physical 64-column BG3 shows its raw ring past an authored wall,
       * where the cartridge never wrote anything meaningful. While a locked
       * view's margin runs past the level, fall back to its rendered-line
       * repeat there, as a bounded plane would. */
      const bool raw_past_wall =
          layer == 2 && edge.beyond_extent && edge_policy != kDkc1EdgeShift;
      if (PPU_bgTilemapWider(g_ppu, layer) != 0 && !raw_past_wall)
        physical_wide_mask = (uint8_t)(physical_wide_mask | bit);
      else
        repeat_mask = (uint8_t)(repeat_mask | bit);
    }
    const uint8_t render_mask =
        (uint8_t)(wide_layer_mask | physical_wide_mask);
    PpuSetWidescreenLayerMask(g_ppu, render_mask);
    /* The shared renderer normally clamps BG3 as a 256-pixel HUD plane.
     * DKC1's cave foreground uses a real 64-column BG3 tilemap instead. A
     * nonzero first line enables the PPU's existing whole-visible-frame BG3
     * path without changing bounded 32-column BG3 scenes. */
    PpuSetWidescreenBg3Widen(
        g_ppu, (physical_wide_mask & 0x04u) != 0 ? 1u : 0u);
    PpuSetWidescreenLayerRepeat(g_ppu, repeat_mask);
    /* reflect: continue the terrain past an authored wall with its own
     * columns mirrored about the wall's screen position. Only the terrain
     * layer scrolls with the camera; a parallax plane keeps its periodic
     * continuation, and a bounded plane its hardware wrap. */
    if (edge_policy == kDkc1EdgeReflect && edge.beyond_extent) {
      const int terrain_layer = Dkc1VideoTerrainLayer(
          wide_layer_mask, g_ppu->bgXsc, Dkc1ReadWram16(0x1b13));
      if (terrain_layer >= 0) {
        PpuSetWidescreenLayerMirrorAxis(g_ppu, (uint8_t)terrain_layer,
                                        edge.left_axis, edge.right_axis);
        /* A mirror copies authored landmarks backwards (DK's house sign
         * reads "K.D"); leave the terrain empty there by default so only the
         * parallax background continues. DKC1_WS_EDGE_MIRROR=1 restores it. */
        const char *mirror = Dkc1FrameEnv("DKC1_WS_EDGE_MIRROR");
        PpuSetWidescreenLayerAxisBlank(g_ppu, (uint8_t)terrain_layer,
                                       !(mirror && mirror[0] == '1'));
      }
    }
    trace.render_layer_mask = render_mask;
    trace.repeat_layer_mask = repeat_mask;
    trace.edge_extension = true;
    Dkc1NoteCenteredFallback(false, wide_layer_mask);
    /* Preserve the cartridge adapter's previous one-frame fallback gate.
     * Rescuing host pixels must not silently widen activation on this frame. */
    Dkc1VideoSetTerrainReady(!cache_rebased);
  } else if (Dkc1VideoIsWidescreen()) {
    trace.centered_fallback = true;
    Dkc1NoteCenteredFallback(true, wide_layer_mask);
    Dkc1RejectWidescreenShadow();
    /* Pillarbox fixed screens (logos, map, title): clear the host row and
     * center the authentic 256 columns. */
    size_t row_bytes = (size_t)Dkc1VideoWidth() * kDkc1VideoBytesPerPixel;
    for (int y = 0; y < kDkc1VideoHeight; y++)
      memset(g_ppu->renderBuffer + (size_t)y * g_ppu->renderPitch,
             0, row_bytes);
    PpuSetExtraSpaceCentered(g_ppu, (uint16_t)Dkc1VideoExtra());
    PpuSetWidescreenPresentationXBias(g_ppu, 0);
    if (stream_bootstrap_rejected) {
      /* The old renderer enabled widened gameplay culls after observing the
       * completed initializer on this boundary. Keep that next-frame
       * gameplay decision byte-identical while refusing only its unproven
       * pixels. The following calibrated frame establishes the clean shadow
       * and ordinary terrain-ready ownership resumes. */
      Dkc1VideoSetTerrainReady(true);
    }
  } else {
    Dkc1ResetWidescreenShadow();
    PpuSetExtraSpace(g_ppu, 0);
    PpuSetWidescreenPresentationXBias(g_ppu, 0);
  }

  Dkc1BabyKongPrepareFrame(g_ppu, g_ram, presentation_bias);

  /* A centered 4:3 frame (fixed lairs, transitions) renders sprites only
   * inside its 256 columns: a counter anchored to the window edge would be
   * cut by the black side bars. There it stays where the game drew it. */
  Dkc1HudOamPublish(!trace.centered_fallback);
  dma_startDma(g_dma, g_snesrecomp_last_hdmaen, true);
  WsShadowDebugBeginFrame();
  for (int channel = 0; channel < 8; channel++) {
    active[channel] = g_dma->channel[channel].hdmaActive;
    if (active[channel])
      SimpleHdma_Init(&channels[channel], &g_dma->channel[channel]);
  }

  int bias_terrain = Dkc1VideoTerrainLayer(wide_layer_mask, g_ppu->bgXsc,
                                           Dkc1ReadWram16(0x1b13));
  if (bias_terrain < 0)
    bias_terrain = 0;
  int line_bias[4] = {0, 0, 0, 0};
  for (int line = 0; line <= 224; line++) {
    Dkc1TrackLayerParallax(line, bias_terrain, extend_world);
    if (extend_world) {
      Dkc1LayerHoldBias(line, bias_terrain, presentation_bias, line_bias);
      Dkc1LogLayerBias(line, bias_terrain, presentation_bias, line_bias);
      for (int layer = 0; layer < 4; layer++)
        g_ppu->hScroll[layer] =
            (uint16_t)(g_ppu->hScroll[layer] + line_bias[layer]);
    } else if (line == 0) {
      Dkc1ResetLayerHold();
    }
    /* The fast renderer implements only modes 1, 2, 3 and 7 and draws any
     * other mode as Mode 7. The boot sequence switches its bottom lines to
     * hi-res Mode 5 by HDMA for the small Rareware logo beside "Nintendo
     * PRESENTS"; render those lines with the per-pixel compatibility
     * renderer, which implements modes 4-6. */
    const uint8_t line_mode = g_ppu->bgmode & 7;
    const uint32_t render_flags = g_ppu->renderFlags;
    if (line_mode >= 4 && line_mode <= 6)
      g_ppu->renderFlags &= ~(uint32_t)kPpuRenderFlags_NewRenderer;
    ppu_runLine(g_ppu, line);
    g_ppu->renderFlags = render_flags;
    if (g_dkc1_line_drawn) g_dkc1_line_drawn(line);
    if (extend_world) {
      for (int layer = 0; layer < 4; layer++)
        g_ppu->hScroll[layer] =
            (uint16_t)(g_ppu->hScroll[layer] - line_bias[layer]);
    }
    for (int channel = 0; channel < 8; channel++) {
      if (active[channel]) SimpleHdma_DoLine(&channels[channel]);
    }
  }

  /* bars: the renderer leaves a clamped margin's columns untouched, so blank
   * them here; nothing authored exists past the wall to show there. */
  if (extend_world &&
      (edge.left < Dkc1VideoExtra() || edge.right < Dkc1VideoExtra())) {
    const int extra = Dkc1VideoExtra();
    const size_t left_bytes =
        (size_t)(extra - edge.left) * kDkc1VideoBytesPerPixel;
    const size_t right_bytes =
        (size_t)(extra - edge.right) * kDkc1VideoBytesPerPixel;
    const size_t right_offset =
        (size_t)(extra + kDkc1VideoNativeWidth + edge.right) *
        kDkc1VideoBytesPerPixel;
    for (int y = 0; y < kDkc1VideoHeight; y++) {
      uint8_t *row = g_ppu->renderBuffer + (size_t)y * g_ppu->renderPitch;
      if (left_bytes) memset(row, 0, left_bytes);
      if (right_bytes) memset(row + right_offset, 0, right_bytes);
    }
  }

  if (trace.centered_fallback &&
      Dkc1VideoPillarboxFill() == kDkc1PillarboxBlur)
    Dkc1FillPillarbox();

  Dkc1BabyKongDrawFrame(g_ppu);

  /* Model the VBlank boundary after the visible lines so the PPU reloads its
   * internal OAM port from OAMADD before the next frame's OAM DMA. */
  (void)ppu_checkOverscan(g_ppu);
  ppu_handleVblank(g_ppu);

  if (trace_enabled) {
    trace.reset = s_ws_trace_reset_pending;
    s_ws_trace_reset_pending = false;
    WsShadowGetMarginStats(0, &trace.shadow_after[0]);
    WsShadowGetMarginStats(1, &trace.shadow_after[1]);
    Dkc1WsTraceEmit(&trace);
  }
  Dkc1ApplyProvenanceOverlay(wide_layer_mask);
  Dkc1HudOamLatch();
}

uint32_t Dkc1ResumePc(void) {
  return s_resume_pc;
}

int Dkc1LastLleResult(void) {
  return s_last_lle_result;
}

/* Required neutral hooks declared by generated funcs.h. */
void RunOneFrameOfGame_Internal(void) {
  Dkc1RunOneFrame();
}

void ResetSpritesFunc(int first) {
  (void)first;
}
