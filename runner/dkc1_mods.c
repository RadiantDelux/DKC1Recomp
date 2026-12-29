/* Lua mod system. See dkc1_mods.h for the host contract and
 * docs/LUA_MODS.md for the Lua API. */
#ifdef DKC1_HAVE_LUA

#include "dkc1_mods.h"
#include "dkc1_achievements.h"
#include "dkc1_dk64_assets.h"
#include "dkc1_menu_art.h"

#include "dkc1_game_font.h"
#include "dkc1_mod_font.h"
#include "dkc1_ghost.h"
#include "dkc1_net.h"
#include "dkc1_screens.h"
#include "dkc1_coop_world.h"
#include "dkc1_spawn.h"
#include "dkc1_video.h"

#include "common_rtl.h"
#include "snes/ppu.h"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

/* Directory listing and mkdir for POSIX and Windows (MSVC has no dirent). */
#ifdef _WIN32
/* The CRT's _findfirst, so windows.h (and its DrawText/LoadImage macros)
 * stays out of this file. */
#include <direct.h>
#include <io.h>
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#define strdup _strdup
typedef struct ModDir {
  intptr_t handle;
  struct _finddata_t data;
  bool first;
} ModDir;
static ModDir *ModDirOpen(const char *path) {
  char pattern[1400];
  snprintf(pattern, sizeof pattern, "%s/*", path);
  ModDir *d = calloc(1, sizeof *d);
  d->handle = _findfirst(pattern, &d->data);
  if (d->handle == -1) { free(d); return NULL; }
  d->first = true;
  return d;
}
static const char *ModDirNext(ModDir *d) {
  if (!d->first && _findnext(d->handle, &d->data) != 0) return NULL;
  d->first = false;
  return d->data.name;
}
static void ModDirClose(ModDir *d) { _findclose(d->handle); free(d); }
static int PlatformMkdir(const char *path) { return _mkdir(path); }
#else
#include <dirent.h>
typedef DIR ModDir;
static ModDir *ModDirOpen(const char *path) { return opendir(path); }
static const char *ModDirNext(ModDir *d) {
  struct dirent *ent = readdir(d);
  return ent ? ent->d_name : NULL;
}
static void ModDirClose(ModDir *d) { closedir(d); }
static int PlatformMkdir(const char *path) { return mkdir(path, 0755); }
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "stb_image.h"
#include "dkc1_game_modes.h"
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "dkc1_mod_symbols.inc"

/* ------------------------------------------------------------------------ */
/* Limits and types                                                          */

enum {
  kMaxMods = 64,
  kMaxHooks = 16,
  kMaxOptions = 24,
  kMaxImages = 64,
  kMaxStorage = 256,
  kMaxNotes = 4,
  kNoteFrames = 240,
  kActorFirst = 0x02,
  kActorLast = 0x32,
  kActorStep = 0x02,
  kMaxFrameWidth = 2304,
  kFrameHeight = 224,
};

static const size_t kModMemoryLimit = 64u << 20;
/* Instruction budget per callback, counted in steps of kBudgetStep. */
enum { kBudgetStep = 10000, kCallBudget = 2000, kLoadBudget = 20000 };

typedef enum Hook {
  kHookUpdate,
  kHookBeforeUpdate,
  kHookHudRender,
  kHookLevelInit,
  kHookLevelExit,
  kHookLivesChanged,
  kHookDeath,
  kHookBanana,
  kHookKongLetter,
  kHookKongSwap,
  kHookStateLoad,
  kHookModsLoaded,
  kHookLevelComplete,
  kHookAreaChange,
  kHookStateSave,
  kHookEnemyDefeated,
  kHookBossHit,
  kHookCheckpoint,
  kHookAnimalMount,
  kHookAnimalDismount,
  kHookAnimalToken,
  kHookActorSpawn,
  kHookActorDespawn,
  kHookBossDefeated,
  kHookNetJoin,
  kHookNetLeave,
  kHookNetChat,
  kHookCount
} Hook;

static const char *const kHookNames[kHookCount] = {
  "HOOK_UPDATE",        "HOOK_BEFORE_UPDATE", "HOOK_ON_HUD_RENDER",
  "HOOK_ON_LEVEL_INIT", "HOOK_ON_LEVEL_EXIT", "HOOK_ON_LIVES_CHANGED",
  "HOOK_ON_DEATH",      "HOOK_ON_BANANA",     "HOOK_ON_KONG_LETTER",
  "HOOK_ON_KONG_SWAP",  "HOOK_ON_STATE_LOAD", "HOOK_ON_MODS_LOADED",
  "HOOK_ON_LEVEL_COMPLETE", "HOOK_ON_AREA_CHANGE", "HOOK_ON_STATE_SAVE",
  "HOOK_ON_ENEMY_DEFEATED", "HOOK_ON_BOSS_HIT", "HOOK_ON_CHECKPOINT",
  "HOOK_ON_ANIMAL_MOUNT", "HOOK_ON_ANIMAL_DISMOUNT", "HOOK_ON_ANIMAL_TOKEN",
  "HOOK_ON_ACTOR_SPAWN", "HOOK_ON_ACTOR_DESPAWN", "HOOK_ON_BOSS_DEFEATED",
  "HOOK_ON_NET_JOIN", "HOOK_ON_NET_LEAVE", "HOOK_ON_NET_CHAT",
};

typedef enum OptionKind { kOptCheckbox, kOptSlider, kOptButton } OptionKind;

typedef struct Option {
  OptionKind kind;
  char name[64];
  int value, min, max;
  int ref;
} Option;

typedef struct Image {
  int w, h;
  uint32_t *px; /* 0xAARRGGBB */
} Image;

typedef struct StorageEntry {
  char key[64];
  char *value;
} StorageEntry;

typedef struct Mod {
  char id[64];
  char name[96];
  char description[256];
  char author[96];
  char version[32];
  char dir[1024];
  char main[1100];
  bool single_file;
  bool enabled;
  bool errored;
  char error[200];
  lua_State *L;
  size_t memory;
  int budget_ticks, budget_limit;
  int hooks[kHookCount][kMaxHooks];
  int hook_count[kHookCount];
  Option options[kMaxOptions];
  int option_count;
  Image images[kMaxImages];
  int image_count;
  StorageEntry storage[kMaxStorage];
  int storage_count;
  bool storage_loaded;
  bool classic_font;       /* hud.font("classic"): the old 6x10 font */
  char incompatible[128];
  char server[128]; /* "-- server:" header: where Join goes with no address */
  bool game_mode;          /* "-- online: game mode": offered on the Online page */
  const char *builtin;     /* a built-in game mode's main.lua, else NULL */
  size_t builtin_size;
  long long stamp;          /* newest file time in the mod, for auto reload */
  int tick_ref;            /* run()/wait() scheduler from the prelude */
  float game_volume;       /* requested game sound level, 0..1 */
  struct ModSound *sounds[64];
  int sound_count;
  struct ModMusic *music[8];
  int music_count;
  struct {
    char name[32];
    char description[96];
    int ref;
  } commands[16];
  int command_count;
} Mod;

static void AudioReleaseMod(Mod *m);
static bool IsConsoleMod(const Mod *m);
static void ConsoleLog(const char *fmt, ...);
static bool IncompatibleWithEnabled(const Mod *m, char *other, size_t size);

typedef struct GameSnapshot {
  bool valid;
  uint16_t entrance, bananas, lives, letters, kong;
  uint8_t end_state;  /* $1929: 01 goal (also briefly on mounting), 03 Kong lost */
  uint8_t brightness; /* $051A low nibble, 15 = full */
  uint16_t player_anim;
  uint8_t tokens[4];  /* $0571..$0574: Winky, Expresso, Rambi, Enguarde */
  bool in_level;      /* a level tile map ($00D5) is loaded */
  uint16_t level_type; /* $0032: 0 jungle … $0C boss lair, $0D Gang-Plank Galleon */
  uint16_t boss_result; /* $1E2B: the arena controller sets 1 when the boss falls */
  bool visible;       /* full brightness, no forced blank */
} GameSnapshot;

/* A level "session" runs from the first in-level frame until the game has
 * left the level: at once after the goal or a death, or after a longer gap
 * otherwise so bonus-room loads stay inside the same level. */
enum { kLevelExitComplete = 1, kLevelExitDeath = 2, kLevelExitQuit = 3 };
enum { kSessionStartFrames = 2, kSessionGapFrames = 150 };
static struct {
  bool active;
  uint16_t level, area, start;
  int reason;
  uint32_t frames;
  int in_frames, out_frames;
  bool goal_pending;
} s_session;

static Dkc1ModsConfig s_config;
static char s_dirs[4][1024];
static char s_user_dir[1024];
static char s_override[1024];
static bool s_has_override;
static Mod s_mods[kMaxMods];
static int s_mod_count;
/* s_mods[0..s_list_count) are the folder mods the Mods page lists; the
 * built-in game modes follow them. */
static int s_list_count;
static bool s_initialized;
static GameSnapshot s_prev;
static uint32_t s_input_now, s_input_prev;

/* Drawing target, valid only while HUD hooks and the menu draw. */
static struct {
  uint8_t *px;
  int w, h;
  size_t pitch;
  bool active;
} s_canvas;
/* A strip under the picture that a mod can ask for (hud.footer). Its rows
 * follow the picture's: y = 224 is its first one. */
enum { kFooterMax = 48 };
static uint32_t s_footer_px[kMaxFrameWidth * kFooterMax];
static int s_footer_h, s_footer_w;
static bool s_footer_ok;
/* Strips left and right of the picture (hud.sides), kSideHeight rows for the
 * whole window height whatever its size. They keep what was drawn until a mod
 * asks for them cleared. */
enum { kSideHeight = 1080, kSideMax = 480 };
static uint32_t s_side_px[2][kSideMax * kSideHeight];
static int s_side_w;          /* this frame; 0: none */
static int s_side_drawn_w;    /* the width s_side_px is laid out for */
static uint32_t s_side_color, s_side_serial;
static bool s_side_ok;
static int s_target;          /* where hud.* draws: 0 picture, 1 left, 2 right */
static const Mod *s_screens_owner;
static uint8_t s_clean[kMaxFrameWidth * kFrameHeight * 4];
static int s_clean_w, s_clean_h;
static bool s_clean_valid;

static struct {
  char text[160];
  int frames;
} s_notes[kMaxNotes];

/* ------------------------------------------------------------------------ */
/* Small helpers                                                             */

static void CopyString(char *dst, size_t size, const char *src) {
  if (!size) return;
  snprintf(dst, size, "%s", src ? src : "");
}

static uint16_t Read16(uint32_t off) {
  return (uint16_t)(g_ram[off & 0x1ffff] |
                    (g_ram[(off + 1) & 0x1ffff] << 8));
}

/* Every mod write to game memory counts here, so RetroAchievements can wait
 * while a mod changes the game (runner/dkc1_achievements.c). */
static uint32_t s_game_writes;
uint32_t Dkc1ModsGameWriteCount(void) { return s_game_writes; }

static void Write16(uint32_t off, uint16_t v) {
  s_game_writes++;
  g_ram[off & 0x1ffff] = (uint8_t)v;
  g_ram[(off + 1) & 0x1ffff] = (uint8_t)(v >> 8);
}

static bool MakeDir(const char *path) {
  return PlatformMkdir(path) == 0 || errno == EEXIST;
}

static bool FileExists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool DirExists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static Mod *ModOf(lua_State *L) { return *(Mod **)lua_getextraspace(L); }

void Dkc1ModsNotify(const char *text) {
  int slot = 0;
  for (int i = 0; i < kMaxNotes; i++) {
    if (s_notes[i].frames <= 0) { slot = i; break; }
    if (s_notes[i].frames < s_notes[slot].frames) slot = i;
  }
  CopyString(s_notes[slot].text, sizeof s_notes[slot].text, text);
  s_notes[slot].frames = kNoteFrames;
}

/* ------------------------------------------------------------------------ */
/* Enabled list and per-mod storage                                          */

static bool IdInList(const char *list, const char *id) {
  size_t n = strlen(id);
  for (const char *p = list; *p;) {
    while (*p == ',' || *p == ' ' || *p == '\n' || *p == '\r') p++;
    const char *e = p;
    while (*e && *e != ',' && *e != '\n' && *e != '\r') e++;
    const char *t = e;
    while (t > p && t[-1] == ' ') t--;
    if ((size_t)(t - p) == n && strncmp(p, id, n) == 0) return true;
    p = e;
  }
  return false;
}

static void SaveEnabledList(void) {
  if (s_has_override || !s_user_dir[0]) return;
  char path[1100];
  snprintf(path, sizeof path, "%s/mods_enabled.txt", s_user_dir);
  FILE *f = fopen(path, "w");
  if (!f) return;
  fputs("# Mods enabled from the in-game Mods menu, one id per line.\n", f);
  for (int i = 0; i < s_mod_count; i++)
    if (s_mods[i].enabled && !s_mods[i].builtin) fprintf(f, "%s\n", s_mods[i].id);
  fclose(f);
}

static char *ReadWholeFile(const char *path, size_t *size_out) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size < 0 || size > (16 << 20)) { fclose(f); return NULL; }
  char *data = malloc((size_t)size + 1);
  if (!data) { fclose(f); return NULL; }
  size_t got = fread(data, 1, (size_t)size, f);
  fclose(f);
  data[got] = 0;
  if (size_out) *size_out = got;
  return data;
}

static void StoragePath(const Mod *m, char *out, size_t size) {
  snprintf(out, size, "%s/mod_storage/%s.txt", s_user_dir, m->id);
}

static void StorageLoad(Mod *m) {
  if (m->storage_loaded) return;
  m->storage_loaded = true;
  if (!s_user_dir[0]) return;
  char path[1200];
  StoragePath(m, path, sizeof path);
  char *data = ReadWholeFile(path, NULL);
  if (!data) return;
  for (char *line = strtok(data, "\n"); line && m->storage_count < kMaxStorage;
       line = strtok(NULL, "\n")) {
    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq = 0;
    StorageEntry *e = &m->storage[m->storage_count++];
    CopyString(e->key, sizeof e->key, line);
    /* Unescape \n and \\ . */
    const char *src = eq + 1;
    char *val = malloc(strlen(src) + 1), *d = val;
    for (; *src; src++) {
      if (*src == '\\' && src[1] == 'n') { *d++ = '\n'; src++; }
      else if (*src == '\\' && src[1] == '\\') { *d++ = '\\'; src++; }
      else if (*src != '\r') *d++ = *src;
    }
    *d = 0;
    e->value = val;
  }
  free(data);
}

static void StorageFlush(Mod *m) {
  if (!s_user_dir[0]) return;
  char path[1200];
  snprintf(path, sizeof path, "%s/mod_storage", s_user_dir);
  MakeDir(path);
  StoragePath(m, path, sizeof path);
  FILE *f = fopen(path, "w");
  if (!f) return;
  for (int i = 0; i < m->storage_count; i++) {
    fprintf(f, "%s=", m->storage[i].key);
    for (const char *s = m->storage[i].value; *s; s++) {
      if (*s == '\n') fputs("\\n", f);
      else if (*s == '\\') fputs("\\\\", f);
      else fputc(*s, f);
    }
    fputc('\n', f);
  }
  fclose(f);
}

static StorageEntry *StorageFind(Mod *m, const char *key) {
  StorageLoad(m);
  for (int i = 0; i < m->storage_count; i++)
    if (strcmp(m->storage[i].key, key) == 0) return &m->storage[i];
  return NULL;
}

static bool StorageSet(Mod *m, const char *key, const char *value) {
  StorageEntry *e = StorageFind(m, key);
  if (!e) {
    if (m->storage_count >= kMaxStorage) return false;
    e = &m->storage[m->storage_count++];
    CopyString(e->key, sizeof e->key, key);
    e->value = NULL;
  }
  free(e->value);
  e->value = strdup(value);
  StorageFlush(m);
  return true;
}

static void StorageRemove(Mod *m, const char *key) {
  StorageEntry *e = StorageFind(m, key);
  if (!e) return;
  free(e->value);
  *e = m->storage[--m->storage_count];
  StorageFlush(m);
}

static void StorageFree(Mod *m) {
  for (int i = 0; i < m->storage_count; i++) free(m->storage[i].value);
  m->storage_count = 0;
  m->storage_loaded = false;
}

/* ------------------------------------------------------------------------ */
/* Mod lifecycle                                                             */

static void SkinRelease(const Mod *m);

static void ModUnload(Mod *m) {
  SkinRelease(m);
  if (m->L) lua_close(m->L);
  m->L = NULL;
  memset(m->hook_count, 0, sizeof m->hook_count);
  m->option_count = 0;
  for (int i = 0; i < m->image_count; i++) free(m->images[i].px);
  m->image_count = 0;
  AudioReleaseMod(m);
  m->command_count = 0;
  m->tick_ref = LUA_NOREF;
  m->game_volume = 1.0f;
  m->memory = 0;
}

/* Records the failure and drops the Lua state. Never call while a Lua call
 * on that state is still running: callers only reach this after pcall. */
static void ModFail(Mod *m, const char *message) {
  fprintf(stderr, "[mod %s] error: %s\n", m->id, message ? message : "?");
  const char *msg = message ? message : "error";
  /* First line only for the menu and the notification. */
  char line[200];
  size_t n = strcspn(msg, "\n");
  if (n >= sizeof line) n = sizeof line - 1;
  memcpy(line, msg, n);
  line[n] = 0;
  CopyString(m->error, sizeof m->error, line);
  m->errored = true;
  ConsoleLog("Error in %s: %s", m->id, line);
  if (IsConsoleMod(m)) {
    ModUnload(m);
    return;
  }
  char note[160];
  snprintf(note, sizeof note, "Mod '%s' stopped: %.120s", m->name, line);
  Dkc1ModsNotify(note);
  ModUnload(m);
}

static int Traceback(lua_State *L) {
  const char *msg = lua_tostring(L, 1);
  if (!msg) msg = luaL_tolstring(L, 1, NULL);
  luaL_traceback(L, L, msg, 1);
  return 1;
}

static void BudgetHook(lua_State *L, lua_Debug *ar) {
  (void)ar;
  Mod *m = ModOf(L);
  if (++m->budget_ticks > m->budget_limit)
    luaL_error(L, "the script ran too long (endless loop?)");
}

/* Calls the function below `nargs` arguments on the stack. On failure the
 * mod is stopped and its state closed. */
static bool CallMod(Mod *m, int nargs, int nresults, int budget) {
  lua_State *L = m->L;
  const int base = lua_gettop(L) - nargs;
  lua_pushcfunction(L, Traceback);
  lua_insert(L, base);
  m->budget_ticks = 0;
  m->budget_limit = budget;
  const int rc = lua_pcall(L, nargs, nresults, base);
  if (rc != LUA_OK) {
    char message[2048];
    CopyString(message, sizeof message, lua_tostring(L, -1));
    lua_settop(L, base - 1);
    ModFail(m, message);
    return false;
  }
  lua_remove(L, base);
  return true;
}

static void *ModAlloc(void *ud, void *ptr, size_t osize, size_t nsize) {
  Mod *m = ud;
  if (!ptr) osize = 0;
  if (nsize == 0) {
    free(ptr);
    m->memory -= osize;
    return NULL;
  }
  if (m->memory - osize + nsize > kModMemoryLimit) return NULL;
  void *p = realloc(ptr, nsize);
  if (p) m->memory = m->memory - osize + nsize;
  return p;
}

static void RegisterApi(lua_State *L);

static bool ModCreateState(Mod *m);

static bool ModLoad(Mod *m) {
  if (!ModCreateState(m)) return false;
  lua_State *L = m->L;
  const int rc = m->builtin
      ? luaL_loadbufferx(L, m->builtin, m->builtin_size, m->main, "t")
      : luaL_loadfilex(L, m->main, "t");
  if (rc != LUA_OK) {
    char message[2048];
    CopyString(message, sizeof message, lua_tostring(L, -1));
    ModFail(m, message);
    return false;
  }
  if (!CallMod(m, 0, 0, kLoadBudget)) return false;
  fprintf(stderr, "[mods] loaded %s (%s)\n", m->id, m->main);
  return true;
}

/* A fresh sandboxed state with the API and the run()/wait() scheduler. */
static bool ModCreateState(Mod *m) {
  ModUnload(m);
  m->errored = false;
  m->error[0] = 0;
#if LUA_VERSION_NUM >= 505
  lua_State *L = lua_newstate(ModAlloc, m, 0x444b4331u);
#else
  lua_State *L = lua_newstate(ModAlloc, m);
#endif
  if (!L) {
    ModFail(m, "out of memory");
    return false;
  }
  m->L = L;
  *(Mod **)lua_getextraspace(L) = m;
  lua_sethook(L, BudgetHook, LUA_MASKCOUNT, kBudgetStep);
  RegisterApi(L);
  static const char kPrelude[] =
      "local resume, status, create, yield = coroutine.resume, "
      "coroutine.status, coroutine.create, coroutine.yield\n"
      "local tasks = {}\n"
      "function wait(frames) return yield(frames or 1) end\n"
      "local function step(t, ...)\n"
      "  local ok, n = resume(t.co, ...)\n"
      "  if not ok then error(n, 0) end\n"
      "  if status(t.co) == 'dead' then return false end\n"
      "  t.left = math.max(1, math.floor(tonumber(n) or 1))\n"
      "  return true\n"
      "end\n"
      "function run(fn, ...)\n"
      "  local t = {co = create(fn)}\n"
      "  if step(t, ...) then tasks[#tasks + 1] = t end\n"
      "  return t.co\n"
      "end\n"
      "return function()\n"
      "  local i = 1\n"
      "  while i <= #tasks do\n"
      "    local t = tasks[i]\n"
      "    t.left = t.left - 1\n"
      "    if t.left <= 0 and not step(t) then table.remove(tasks, i)\n"
      "    else i = i + 1 end\n"
      "  end\n"
      "end\n";
  if (luaL_loadbufferx(L, kPrelude, sizeof kPrelude - 1, "=prelude", "t") !=
          LUA_OK ||
      !CallMod(m, 0, 1, kLoadBudget))
    return false;
  m->tick_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return true;
}

/* Reads `-- key: value` header lines (sm64coopdx style) from main.lua. */
static void ReadHeader(Mod *m) {
  CopyString(m->name, sizeof m->name, m->id);
  char *file = m->builtin ? NULL : ReadWholeFile(m->main, NULL);
  const char *text = m->builtin ? m->builtin : file;
  if (!text) return;
  char line[512];
  for (int n = 0; n < 40 && *text; n++) {
    const size_t len = strcspn(text, "\n");
    snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line - 1 ? len : sizeof line - 1), text);
    text += len + (text[len] == '\n');
    char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "--", 2) != 0) {
      if (*p == '\n' || *p == '\r' || !*p) continue;
      break;
    }
    p += 2;
    while (*p == ' ') p++;
    char *colon = strchr(p, ':');
    if (!colon) continue;
    *colon = 0;
    char *value = colon + 1;
    while (*value == ' ') value++;
    value[strcspn(value, "\r\n")] = 0;
    for (char *k = p; *k; k++) *k = (char)tolower((unsigned char)*k);
    /* sm64coopdx colour codes like \#ff0000\ are dropped. */
    char clean[512], *d = clean;
    for (const char *s = value; *s && d < clean + sizeof clean - 1; s++) {
      if (s[0] == '\\' && s[1] == '#') {
        const char *end = strchr(s + 2, '\\');
        if (end) { s = end; continue; }
      }
      *d++ = *s;
    }
    *d = 0;
    if (strcmp(p, "name") == 0) CopyString(m->name, sizeof m->name, clean);
    else if (strcmp(p, "description") == 0)
      CopyString(m->description, sizeof m->description, clean);
    else if (strcmp(p, "author") == 0)
      CopyString(m->author, sizeof m->author, clean);
    else if (strcmp(p, "incompatible") == 0)
      CopyString(m->incompatible, sizeof m->incompatible, clean);
    else if (strcmp(p, "version") == 0)
      CopyString(m->version, sizeof m->version, clean);
    else if (strcmp(p, "server") == 0)
      CopyString(m->server, sizeof m->server, clean);
    else if (strcmp(p, "online") == 0) {
      for (char *k = clean; *k; k++) *k = (char)tolower((unsigned char)*k);
      m->game_mode = strstr(clean, "game mode") != NULL;
    }
  }
  free(file);
}

static Mod *FindMod(const char *id) {
  for (int i = 0; i < s_mod_count; i++)
    if (strcmp(s_mods[i].id, id) == 0) return &s_mods[i];
  return NULL;
}

static int CompareMods(const void *a, const void *b) {
  return strcmp(((const Mod *)a)->id, ((const Mod *)b)->id);
}

/* A built-in game mode's id (game_modes/<id>, compiled in). */
static bool IsGameModeId(const char *id) {
  for (int i = 0; i < kGameModeFileCount; i++)
    if (!strcmp(kGameModeFiles[i].mode, id)) return true;
  return false;
}

/* The built-in game modes, after the folder mods: never listed on the Mods
 * page, turned on from the Online page's Game mode row. */
static void AddGameModes(void) {
  for (int i = 0; i < kGameModeFileCount && s_mod_count < kMaxMods; i++) {
    const GameModeFile *gm = &kGameModeFiles[i];
    if (strcmp(gm->name, "main.lua") != 0 || FindMod(gm->mode)) continue;
    Mod *m = &s_mods[s_mod_count++];
    memset(m, 0, sizeof *m);
    CopyString(m->id, sizeof m->id, gm->mode);
    /* Its folder in the user's mods, for storage-free extras; it need not exist. */
    snprintf(m->dir, sizeof m->dir, "%s/%s", s_config.mod_dir_count ? s_dirs[0] : ".", gm->mode);
    snprintf(m->main, sizeof m->main, "=%s", gm->mode);
    m->builtin = (const char *)gm->data;
    m->builtin_size = gm->size;
    ReadHeader(m);
    m->game_mode = true;
  }
}

static const char *SavedGameMode(void);
static struct Mod *OnlineModeMod(void);
static void ToggleMod(Mod *m);

static void ScanDir(const char *root) {
  ModDir *dir = ModDirOpen(root);
  if (!dir) return;
  const char *entry;
  while ((entry = ModDirNext(dir)) && s_mod_count < kMaxMods) {
    if (entry[0] == '.' || entry[0] == '_') continue;
    char path[1024], main[1100];
    snprintf(path, sizeof path, "%s/%s", root, entry);
    char id[64];
    bool single = false;
    if (DirExists(path)) {
      snprintf(main, sizeof main, "%s/main.lua", path);
      if (!FileExists(main)) continue;
      CopyString(id, sizeof id, entry);
    } else {
      size_t n = strlen(entry);
      if (n < 5 || strcmp(entry + n - 4, ".lua") != 0) continue;
      CopyString(main, sizeof main, path);
      CopyString(path, sizeof path, root);
      snprintf(id, sizeof id, "%.*s", (int)(n - 4), entry);
      single = true;
    }
    if (FindMod(id)) continue; /* an earlier folder already has this id */
    if (IsGameModeId(id)) continue; /* the built-in game mode wins */
    Mod *m = &s_mods[s_mod_count++];
    memset(m, 0, sizeof *m);
    CopyString(m->id, sizeof m->id, id);
    CopyString(m->dir, sizeof m->dir, path);
    CopyString(m->main, sizeof m->main, main);
    m->single_file = single;
    ReadHeader(m);
  }
  ModDirClose(dir);
}

static void FireSimple(Hook hook);

/* Mods that are on until the player first changes something in the Mods menu
 * (which writes mods_enabled.txt): comma-separated ids, none by default. */
static const char kDefaultMods[] = "";

static void LoadAll(void) {
  char *saved = NULL;
  const char *enabled = "";
  if (!s_has_override && s_user_dir[0]) {
    char path[1100];
    snprintf(path, sizeof path, "%s/mods_enabled.txt", s_user_dir);
    saved = ReadWholeFile(path, NULL);
    enabled = saved ? saved : kDefaultMods;
  }
  s_mod_count = 0;
  for (int i = 0; i < s_config.mod_dir_count; i++) ScanDir(s_dirs[i]);
  qsort(s_mods, (size_t)s_mod_count, sizeof *s_mods, CompareMods);
  s_list_count = s_mod_count;
  AddGameModes();
  /* Skins for the online ghosts, also from mods that are off. */
  Dkc1GhostSkinsFree();
  int skins = 0;
  for (int i = 0; i < s_mod_count; i++) {
    char path[1100];
    if (s_mods[i].single_file) continue;
    snprintf(path, sizeof path, "%s/ghosts.bin", s_mods[i].dir);
    skins += Dkc1GhostSkinsLoad(path);
  }
  if (skins) fprintf(stderr, "[mods] %d ghost skins\n", skins);
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    m->enabled = s_has_override ? IdInList(s_override, m->id)
               : m->builtin ? !strcmp(SavedGameMode(), m->id)
                            : IdInList(enabled, m->id);
    char other[96];
    if (m->enabled && IncompatibleWithEnabled(m, other, sizeof other)) {
      m->enabled = false;
      fprintf(stderr, "[mods] %s skipped: incompatible with %s\n", m->id, other);
      continue;
    }
    if (m->enabled) ModLoad(m);
  }
  free(saved);
  s_prev.valid = false;
  FireSimple(kHookModsLoaded);
}

static void UnloadAll(void) {
  for (int i = 0; i < s_mod_count; i++) {
    ModUnload(&s_mods[i]);
    StorageFree(&s_mods[i]);
  }
  s_mod_count = 0;
}

static void NetStartFromEnvironment(void);
static void OnlineLoad(void);
static void OnlineSetPort(int port);

/* Menu textures from the user's DK64 ROM, once per process. */
static void LoadDk64Textures(void) {
  static bool tried;
  if (tried) return;
  tried = true;
  const char *env = getenv("DKC1_DK64_ROM");
  if (env && !strcmp(env, "0")) return;
  char path[1024];
  if (env && *env) {
    CopyString(path, sizeof path, env);
  } else if (!Dkc1Dk64Find(s_config.dk64_dirs, s_config.dk64_dir_count, path,
                           sizeof path)) {
    return;
  }
  char error[160];
  if (Dkc1Dk64Load(path, error, sizeof error))
    fprintf(stderr, "[menu] Donkey Kong 64 textures loaded\n");
  else
    fprintf(stderr, "[menu] %s: %s\n", path, error);
}

void Dkc1ModsInit(const Dkc1ModsConfig *config) {
  if (s_initialized) Dkc1ModsShutdown();
  memset(&s_config, 0, sizeof s_config);
  if (config) s_config = *config;
  if (s_config.mod_dir_count > 4) s_config.mod_dir_count = 4;
  for (int i = 0; i < s_config.mod_dir_count; i++) {
    CopyString(s_dirs[i], sizeof s_dirs[i], s_config.mod_dirs[i]);
    s_config.mod_dirs[i] = s_dirs[i];
  }
  CopyString(s_user_dir, sizeof s_user_dir, s_config.user_dir);
  s_has_override = s_config.enable_override != NULL;
  CopyString(s_override, sizeof s_override, s_config.enable_override);
  if (s_user_dir[0] && s_config.mod_dir_count > 0) MakeDir(s_dirs[0]);
  s_initialized = true;
  Dkc1GhostSetRom(s_config.rom, s_config.rom_size);
  Dkc1GameFontLoad(s_config.rom, s_config.rom_size);
  if (s_config.dk64_dir_count > 4) s_config.dk64_dir_count = 4;
  LoadDk64Textures();
  for (int i = 0; i < 4; i++) s_config.dk64_dirs[i] = NULL; /* caller's memory */
  LoadAll();
  int enabled = Dkc1ModsEnabledCount();
  fprintf(stderr, "[mods] %d found, %d enabled\n", s_mod_count, enabled);
  OnlineLoad();
  /* The saved game mode, now that online.cfg is read. */
  if (!s_has_override) {
    Mod *mode = OnlineModeMod();
    if (mode && mode->builtin && !mode->enabled) ToggleMod(mode);
  }
  NetStartFromEnvironment();
}

static void ConsoleShutdown(void);

void Dkc1ModsShutdown(void) {
  Dkc1NetLeave();
  Dkc1GhostFree();
  Dkc1GhostSkinsFree();
  ConsoleShutdown();
  UnloadAll();
  s_initialized = false;
}

void Dkc1ModsReload(void) {
  if (!s_initialized) return;
  UnloadAll();
  LoadAll();
  char note[96];
  snprintf(note, sizeof note, "Mods reloaded (%d enabled)",
           Dkc1ModsEnabledCount());
  Dkc1ModsNotify(note);
}

int Dkc1ModsEnabledCount(void) {
  int n = 0;
  for (int i = 0; i < s_mod_count; i++)
    if (s_mods[i].enabled && s_mods[i].L) n++;
  return n;
}

/* Enabled mods among those the Mods page lists. */
static int ListedEnabledCount(void) {
  int n = 0;
  for (int i = 0; i < s_list_count; i++)
    if (s_mods[i].enabled && s_mods[i].L) n++;
  return n;
}

/* ------------------------------------------------------------------------ */
/* Hook dispatch                                                             */

typedef int (*PushArgs)(lua_State *L, const void *ctx);

static void Fire(Hook hook, PushArgs push, const void *ctx) {
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    for (int h = 0; m->L && h < m->hook_count[hook]; h++) {
      lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->hooks[hook][h]);
      const int n = push ? push(m->L, ctx) : 0;
      if (!CallMod(m, n, 0, kCallBudget)) break;
    }
  }
}

static void FireSimple(Hook hook) { Fire(hook, NULL, NULL); }

static int PushInts(lua_State *L, const void *ctx) {
  const int *v = ctx;
  for (int i = 1; i <= v[0]; i++) lua_pushinteger(L, v[i]);
  return v[0];
}

static void FireInts(Hook hook, int count, int a, int b) {
  const int v[3] = {count, a, b};
  Fire(hook, PushInts, v);
}

/* Entrance table: every $003E value with the level it belongs to. */
typedef struct EntranceInfo {
  uint8_t id;
  uint16_t level; /* main entrance of the level, 0xffff for none */
  const char *kind; /* main, checkpoint, bonus, bonus_exit, warp, map, shop, other */
  uint8_t world;
  uint8_t order; /* 1.. in the game's level order on main entrances, else 0 */
  const char *name, *raw;
} EntranceInfo;
static const EntranceInfo kEntrances[] = {
#include "dkc1_mod_levels.inc"
};
static const char *const kWorldNames[] = {
  "", "Kongo Jungle", "Monkey Mines", "Vine Valley", "Gorilla Glacier",
  "Kremkroc Industries, Inc.", "Chimp Caverns", "Gang-Plank Galleon"};

static const EntranceInfo *FindEntrance(unsigned id) {
  for (size_t i = 0; i < sizeof kEntrances / sizeof *kEntrances; i++)
    if (kEntrances[i].id == id) return &kEntrances[i];
  return NULL;
}

/* The level an entrance belongs to; unknown ones stand for themselves. */
static uint16_t LevelOf(unsigned entrance) {
  const EntranceInfo *e = FindEntrance(entrance);
  return e && e->level != 0xffff ? e->level : (uint16_t)entrance;
}

static const char *StartKind(unsigned entrance) {
  const EntranceInfo *e = FindEntrance(entrance);
  return e ? e->kind : "other";
}

static int PushLevelInit(lua_State *L, const void *ctx) {
  (void)ctx;
  lua_pushinteger(L, s_session.level);
  lua_pushstring(L, StartKind(s_session.start));
  return 2;
}

static int PlayerSlot(void);

static GameSnapshot TakeSnapshot(void) {
  GameSnapshot s;
  s.valid = true;
  /* $0032 is the level type (0 jungle, 1 Torchlight Trouble, 5 mine cart,
   * $0C boss lair, $0D Gangplank Galleon…), not a "playing" flag; the
   * title, menus and world map all run with no level tile map. */
  s.in_level = g_ram[0x00d5] != 0;
  s.level_type = Read16(0x0032);
  s.boss_result = Read16(0x1e2b);
  s.end_state = g_ram[0x1929];
  s.brightness = g_ram[0x051a] & 0x0f;
  {
    const int slot = PlayerSlot();
    s.player_anim = slot >= 0 ? Read16(0x10d1 + (uint32_t)slot) : 0;
  }
  memcpy(s.tokens, &g_ram[0x0571], 4);
  s.visible = (g_ram[0x051a] & 0x8f) == 0x0f;
  s.entrance = Read16(0x003e);
  s.bananas = Read16(0x057b);
  s.lives = Read16(0x0575);
  s.letters = Read16(0x057f);
  s.kong = Read16(0x056f);
  return s;
}

void Dkc1ModsBeforeFrame(uint32_t *input) {
  if (!s_initialized || !input) return;
  uint32_t value = *input;
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    for (int h = 0; m->L && h < m->hook_count[kHookBeforeUpdate]; h++) {
      lua_State *L = m->L;
      lua_rawgeti(L, LUA_REGISTRYINDEX, m->hooks[kHookBeforeUpdate][h]);
      lua_pushinteger(L, value & 0xfff);
      lua_pushinteger(L, (value >> 12) & 0xfff);
      if (!CallMod(m, 2, 2, kCallBudget)) break;
      if (lua_isinteger(L, -2))
        value = (value & ~0xfffu) | ((uint32_t)lua_tointeger(L, -2) & 0xfff);
      if (lua_isinteger(L, -1))
        value = (value & ~0xfff000u) |
                (((uint32_t)lua_tointeger(L, -1) & 0xfff) << 12);
      lua_pop(L, 2);
    }
  }
  *input = value;
  s_input_prev = s_input_now;
  s_input_now = value;
}

static void EndSession(void) {
  if (!s_session.active) return;
  s_session.active = false;
  FireInts(kHookLevelExit, 2, s_session.level, s_session.reason);
}

/* dkc.warp_next: the next level picked on the world map loads this entrance
 * instead. The map keeps the chosen level's entrance in $003E and the game
 * reads it once the screen has faded out, so it is swapped as the fade
 * starts. Only entrances of levels (main or checkpoint) are swapped. */
static uint16_t s_warp_next;

static void ApplyWarp(const GameSnapshot *now, const GameSnapshot *was) {
  if (!s_warp_next || now->in_level || !was || was->in_level) return;
  if (!(was->brightness == 15 && now->brightness < 15)) return;
  const EntranceInfo *e = FindEntrance(now->entrance);
  if (!e || (strcmp(e->kind, "main") != 0 && strcmp(e->kind, "checkpoint") != 0)) return;
  Write16(0x003e, s_warp_next);
  s_warp_next = 0;
}

static void UpdateSession(const GameSnapshot *now, const GameSnapshot *was) {
  if (now->in_level) { s_session.in_frames++; s_session.out_frames = 0; }
  else { s_session.out_frames++; s_session.in_frames = 0; }
  if (!s_session.active) {
    if (now->in_level && s_session.in_frames >= kSessionStartFrames) {
      s_session.active = true;
      s_session.start = s_session.area = now->entrance;
      s_session.level = LevelOf(now->entrance);
      s_session.reason = kLevelExitQuit;
      s_session.frames = 0;
      s_session.goal_pending = false;
      Fire(kHookLevelInit, PushLevelInit, NULL);
    }
    return;
  }
  if (now->in_level) {
    s_session.frames++;
    if (now->entrance != s_session.area &&
        s_session.in_frames >= kSessionStartFrames) {
      FireInts(kHookAreaChange, 2, now->entrance, s_session.area);
      s_session.area = now->entrance;
    }
    /* Loading also passes through $1929 values, but always with the screen
     * dark; the goal and a lost Kong happen in plain view. $1929 = 01 also
     * shows for a moment when mounting an animal buddy, so the goal only
     * counts once the screen starts fading out with it still set. */
    if (was && s_session.reason == kLevelExitQuit) {
      if (now->end_state == 0x01 && was->end_state != 0x01 && now->visible &&
          s_session.frames > 30)
        s_session.goal_pending = true;
      if (now->end_state != 0x01) s_session.goal_pending = false;
      const bool dead_anim = (now->player_anim == 0x10 || now->player_anim == 0x78) &&
                             now->player_anim != was->player_anim;
      /* A boss lair has no goal: its arena controller (sprite $6C) sets
       * $1E2B = 1 for a few frames when the boss is beaten. */
      const bool boss_beaten = (now->level_type == 0x0c || now->level_type == 0x0d) &&
                               now->boss_result == 1 && was->boss_result != 1;
      if (boss_beaten) {
        s_session.goal_pending = false;
        s_session.reason = kLevelExitComplete;
        FireInts(kHookBossDefeated, 1, s_session.level, 0);
        FireInts(kHookLevelComplete, 1, s_session.level, 0);
      } else if (s_session.goal_pending && now->brightness < 15) {
        s_session.goal_pending = false;
        s_session.reason = kLevelExitComplete;
        FireInts(kHookLevelComplete, 1, s_session.level, 0);
      } else if (now->visible &&
                 ((now->end_state == 0x03 && was->end_state != 0x03) || dead_anim)) {
        s_session.reason = kLevelExitDeath;
        FireInts(kHookDeath, 1, s_session.level, 0);
      }
    }
  }
  const int gap = s_session.reason == kLevelExitQuit ? kSessionGapFrames : 1;
  if (!now->in_level && s_session.out_frames >= gap) EndSession();
}

/* Actor events: compare the actor table ($0D45 ids, $10D1 animations)
 * with the last frame. Animation and sprite ids come from the disassembly. */
enum { kSlotCount = (kActorLast - kActorFirst) / kActorStep + 1 };
static struct {
  bool valid;
  uint16_t id[kSlotCount], anim[kSlotCount];
  int riding; /* sprite id of the ridden buddy, 0 when on foot */
} s_actors;

static bool IsDefeatAnimation(uint16_t anim) {
  switch (anim) {
    case 0x0ea: /* Kritter */      case 0x0ee: /* Klump */
    case 0x0fd: /* Necky */        case 0x100: /* MiniNecky */
    case 0x10a: /* Klaptrap */     case 0x18f: /* Klaptrap stomped */
    case 0x114: /* Zinger */       case 0x121: /* Slippa */
    case 0x13a: /* Army */         case 0x150: /* Krusha */
    case 0x15c: /* Gnawty */       case 0x168: /* Manky Kong */
    case 0x16c: /* Chomps */       case 0x16e: /* Squidge */
    case 0x171: /* Bitesize */     case 0x174: /* Chomps Jr. */
    case 0x19b: /* Queen B. */     case 0x1a3: /* Master Necky */
    case 0x1b2: /* King K. Rool */
      return true;
    default:
      return false;
  }
}

static bool IsBossHurtAnimation(uint16_t anim) {
  return anim == 0x195 /* Very Gnawty */ || anim == 0x19a /* Queen B. */ ||
         anim == 0x1a2 /* Master Necky */ || anim == 0x1a8 /* K. Rool */;
}

/* The buddy a Kong is riding: its actor shows the Kong-riding animation. */
static int RiddenBuddy(void) {
  for (int i = 0; i < kSlotCount; i++) {
    const uint16_t id = s_actors.id[i], anim = s_actors.anim[i];
    if (id < 0x09 || id > 0x0c) continue;
    switch (anim) {
      case 0x01b: case 0x01c: case 0x01d: case 0x05b: /* DK riding */
      case 0x083: case 0x084: case 0x085: case 0x0c3: /* Diddy riding */
        return id;
      default:
        break;
    }
  }
  return 0;
}

static const uint8_t kTokenBuddy[4] = {0x0b, 0x0a, 0x09, 0x0c};

static void ActorEvents(const GameSnapshot *now, const GameSnapshot *was) {
  if (!now->in_level || !s_session.active) {
    s_actors.valid = false;
    s_actors.riding = 0;
    return;
  }
  uint16_t id[kSlotCount], anim[kSlotCount];
  for (int i = 0; i < kSlotCount; i++) {
    const uint32_t slot = (uint32_t)(kActorFirst + i * kActorStep);
    id[i] = Read16(0x0d45 + slot);
    anim[i] = Read16(0x10d1 + slot);
  }
  if (s_actors.valid) {
    for (int i = 0; i < kSlotCount; i++) {
      const int slot = kActorFirst + i * kActorStep;
      const uint16_t old_id = s_actors.id[i];
      if (id[i] != old_id) {
        if (old_id) FireInts(kHookActorDespawn, 2, slot, old_id);
        if (id[i]) FireInts(kHookActorSpawn, 2, slot, id[i]);
        /* A broken checkpoint barrel turns into the star spawner. */
        if (old_id == 0x4a && id[i] == 0x65)
          FireInts(kHookCheckpoint, 1, Read16(0x0b19 + (uint32_t)slot), 0);
        continue;
      }
      if (anim[i] == s_actors.anim[i] || !id[i]) continue;
      if (IsDefeatAnimation(anim[i])) {
        const int v[4] = {3, id[i], Read16(0x0b19 + (uint32_t)slot),
                          Read16(0x0bc1 + (uint32_t)slot)};
        Fire(kHookEnemyDefeated, PushInts, v);
      } else if (IsBossHurtAnimation(anim[i])) {
        FireInts(kHookBossHit, 1, id[i], 0);
      }
    }
  }
  memcpy(s_actors.id, id, sizeof id);
  memcpy(s_actors.anim, anim, sizeof anim);
  const bool first = !s_actors.valid;
  s_actors.valid = true;
  const int riding = RiddenBuddy();
  if (!first && riding != s_actors.riding) {
    if (s_actors.riding) FireInts(kHookAnimalDismount, 1, s_actors.riding, 0);
    if (riding) FireInts(kHookAnimalMount, 1, riding, 0);
  }
  s_actors.riding = riding;
  if (was)
    for (int b = 0; b < 4; b++)
      if (now->tokens[b] > was->tokens[b])
        FireInts(kHookAnimalToken, 2, kTokenBuddy[b], now->tokens[b]);
}

static void WatchMods(void);

static void NetService(bool fresh);

void Dkc1ModsAfterFrame(void) {
  if (s_initialized) WatchMods();
  if (s_initialized) NetService(true);
  if (!s_initialized || Dkc1ModsEnabledCount() == 0) {
    s_prev.valid = false;
    s_session.active = false;
    return;
  }
  /* Read the game before any mod runs, so a mod that rewrites a counter
   * (infinite lives) cannot hide the change from the events. */
  const GameSnapshot now = TakeSnapshot();
  ApplyWarp(&now, s_prev.valid ? &s_prev : NULL);
  UpdateSession(&now, s_prev.valid ? &s_prev : NULL);
  ActorEvents(&now, s_prev.valid ? &s_prev : NULL);
  if (s_prev.valid) {
    const GameSnapshot was = s_prev;
    if (now.lives != was.lives)
      FireInts(kHookLivesChanged, 2, now.lives, was.lives);
    if (now.bananas != was.bananas)
      FireInts(kHookBanana, 2, now.bananas, (int)now.bananas - was.bananas);
    if (now.letters != was.letters)
      FireInts(kHookKongLetter, 2, now.letters, now.letters & ~was.letters);
    if (now.kong != was.kong) FireInts(kHookKongSwap, 2, now.kong, was.kong);
  }
  s_prev = now;
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    if (!m->L || m->tick_ref == LUA_NOREF) continue;
    lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->tick_ref);
    CallMod(m, 0, 0, kCallBudget);
  }
  FireSimple(kHookUpdate);
}

/* Quick-save sidecar ("<state>.mods"): the level session plus one string
 * per mod from HOOK_ON_STATE_SAVE, handed back on HOOK_ON_STATE_LOAD. */
enum { kMaxStateData = 256 * 1024 };

bool Dkc1ModsSaveState(const char *path) {
  if (!s_initialized || !path || Dkc1ModsEnabledCount() == 0) return false;
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  fprintf(f, "DKC1MODSTATE 1\nsession %d %u %u %u %u %d %d %d\n",
          s_session.active ? 1 : 0, s_session.level, s_session.area,
          s_session.start, s_session.frames, s_session.reason,
          s_session.in_frames, s_session.out_frames);
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    for (int h = 0; m->L && h < m->hook_count[kHookStateSave]; h++) {
      lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->hooks[kHookStateSave][h]);
      if (!CallMod(m, 0, 1, kCallBudget)) break;
      size_t n = 0;
      const char *data =
          lua_type(m->L, -1) == LUA_TSTRING ? lua_tolstring(m->L, -1, &n) : NULL;
      if (data && n <= kMaxStateData)
        fprintf(f, "mod %s %d %zu\n", m->id, h, n), fwrite(data, 1, n, f),
            fputc('\n', f);
      else if (data)
        fprintf(stderr, "[mod %s] state data over %d bytes ignored\n", m->id,
                kMaxStateData);
      lua_pop(m->L, 1);
    }
  }
  const bool ok = fclose(f) == 0;
  return ok;
}

typedef struct { const char *data; size_t size; } StateBlob;
static int PushStateBlob(lua_State *L, const void *ctx) {
  const StateBlob *b = ctx;
  if (b && b->data) lua_pushlstring(L, b->data, b->size);
  else lua_pushnil(L);
  return 1;
}

void Dkc1ModsLoadState(const char *path) {
  if (!s_initialized) return;
  s_prev.valid = false;
  /* The moment before the load ends here: close its level as quit. */
  EndSession();
  s_session.in_frames = s_session.out_frames = 0;
  size_t size = 0;
  char *file = path ? ReadWholeFile(path, &size) : NULL;
  if (file && strncmp(file, "DKC1MODSTATE 1\n", 15) != 0) {
    free(file);
    file = NULL;
  }
  if (file) {
    int active = 0, reason = kLevelExitQuit, in_frames = 0, out_frames = 0;
    unsigned level = 0, area = 0, start = 0, frames = 0;
    if (sscanf(file + 15, "session %d %u %u %u %u %d %d %d", &active, &level,
               &area, &start, &frames, &reason, &in_frames, &out_frames) == 8 &&
        active) {
      /* Resume the saved level silently: no INIT, the mods restore their
       * own view from their data. */
      s_session.active = true;
      s_session.level = (uint16_t)level;
      s_session.area = (uint16_t)area;
      s_session.start = (uint16_t)start;
      s_session.frames = frames;
      s_session.reason = reason;
      s_session.in_frames = in_frames;
    }
  }
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    for (int h = 0; m->L && h < m->hook_count[kHookStateLoad]; h++) {
      StateBlob blob = {NULL, 0};
      char header[160];
      snprintf(header, sizeof header, "\nmod %s %d ", m->id, h);
      const char *at = file ? strstr(file, header) : NULL;
      size_t n = 0;
      if (at && sscanf(at + strlen(header), "%zu", &n) == 1) {
        const char *body = strchr(at + strlen(header), '\n');
        if (body && (size_t)(file + size - (body + 1)) >= n)
          blob.data = body + 1, blob.size = n;
      }
      lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->hooks[kHookStateLoad][h]);
      PushStateBlob(m->L, &blob);
      if (!CallMod(m, 1, 0, kCallBudget)) break;
    }
  }
  free(file);
}

void Dkc1ModsOnStateLoaded(void) { Dkc1ModsLoadState(NULL); }

/* ------------------------------------------------------------------------ */
/* Canvas drawing                                                            */

/* Colours: 0xRRGGBB is opaque; hud.rgba() stores (255 - alpha) in the top
 * byte so plain hex literals never come out invisible. */
static int FooterRows(void) { return s_target ? 0 : s_footer_h; }
/* Columns menu text may use while it slides (DrawMarquee); open otherwise. */
static int s_clip_x0 = 0, s_clip_x1 = 1 << 30;

static void BlendPixel(int x, int y, uint32_t color) {
  if (x < 0 || y < 0 || x >= s_canvas.w || y >= s_canvas.h + FooterRows()) return;
  if (x < s_clip_x0 || x >= s_clip_x1) return;
  const uint32_t alpha = 255u - (color >> 24);
  if (!alpha) return;
  uint32_t *p = y >= s_canvas.h
      ? s_footer_px + (size_t)(y - s_canvas.h) * s_canvas.w + x
      : (uint32_t *)(s_canvas.px + (size_t)y * s_canvas.pitch) + x;
  if (alpha == 255) {
    *p = (*p & 0xff000000u) | (color & 0xffffffu);
    return;
  }
  const uint32_t d = *p, inv = 255 - alpha;
  const uint32_t r = (((color >> 16) & 255) * alpha + ((d >> 16) & 255) * inv) / 255;
  const uint32_t g = (((color >> 8) & 255) * alpha + ((d >> 8) & 255) * inv) / 255;
  const uint32_t b = ((color & 255) * alpha + (d & 255) * inv) / 255;
  *p = (d & 0xff000000u) | (r << 16) | (g << 8) | b;
}

static void FillRect(int x, int y, int w, int h, uint32_t color) {
  int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
  int x1 = x + w > s_canvas.w ? s_canvas.w : x + w;
  const int bottom = s_canvas.h + FooterRows();
  int y1 = y + h > bottom ? bottom : y + h;
  for (int yy = y0; yy < y1; yy++)
    for (int xx = x0; xx < x1; xx++) BlendPixel(xx, yy, color);
}

/* Decodes one UTF-8 code point; anything outside Latin-1 becomes '?'. */
static int NextGlyph(const char **s) {
  const unsigned char *p = (const unsigned char *)*s;
  int c = *p++;
  if (c >= 0x80) {
    int extra = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2
              : (c & 0xf8) == 0xf0 ? 3 : 0;
    int cp = c & (0x3f >> extra);
    for (int i = 0; i < extra && (*p & 0xc0) == 0x80; i++)
      cp = (cp << 6) | (*p++ & 0x3f);
    c = extra ? cp : '?';
  }
  *s = (const char *)p;
  if (c < kDkc1ModFontFirst || c > kDkc1ModFontLast) c = '?';
  return c;
}

/* Text uses the game's outlined font (read from the ROM) unless it is
 * unavailable or a mod picked the classic 6x10 font for its own drawing. */
static bool s_classic_text;

static bool ClassicText(void) {
  return s_classic_text || !Dkc1GameFontReady();
}

static int GlyphAdvance(int c) {
  if (ClassicText()) return kDkc1ModFontWidth;
  const Dkc1GameGlyph *g = Dkc1GameFontGlyph(c);
  /* Neighbouring outlines overlap by one pixel, like the world map. */
  return g->width ? g->width - 1 : 4;
}

static int TextWidth(const char *text, int scale) {
  int best = 0, cur = 0;
  const int tail = ClassicText() ? 0 : 1;
  for (const char *s = text; *s;) {
    if (*s == '\n') { s++; cur = 0; continue; }
    cur += GlyphAdvance(NextGlyph(&s)) * scale;
    if (cur + tail * scale > best) best = cur + tail * scale;
  }
  return best;
}

/* Bytes of text (whole UTF-8 characters) that fit in a width. */
static int FitText(const char *text, int width) {
  int cur = ClassicText() ? 0 : 1;
  const char *s = text;
  while (*s && *s != '\n') {
    const char *before = s;
    cur += GlyphAdvance(NextGlyph(&s));
    if (cur > width) return (int)(before - text);
  }
  return (int)(s - text);
}

static int TextLines(const char *text) {
  int lines = 1;
  for (const char *s = text; *s; s++) lines += *s == '\n';
  return lines;
}

/* Draws fill pixels in color and the outline in outline (alpha kept). */
static void DrawTextOutlined(const char *text, int x, int y, uint32_t color,
                             uint32_t outline, int scale) {
  int cx = x;
  for (const char *s = text; *s;) {
    if (*s == '\n') {
      s++;
      cx = x;
      y += kDkc1ModFontHeight * scale;
      continue;
    }
    const int c = NextGlyph(&s);
    if (ClassicText()) {
      const uint8_t *g = kDkc1ModFont[c - kDkc1ModFontFirst];
      for (int row = 0; row < kDkc1ModFontHeight; row++)
        for (int col = 0; col < kDkc1ModFontWidth; col++)
          if (g[row] & (0x80 >> col))
            FillRect(cx + col * scale, y + row * scale, scale, scale, color);
    } else {
      const Dkc1GameGlyph *g = Dkc1GameFontGlyph(c);
      /* Cell row 0 is one pixel above y, so ink starts at y + 1 like the
       * classic font and accents use the rows above. */
      for (int row = 0; row < kDkc1GameFontCell; row++)
        for (int col = 0; col < g->width; col++) {
          const uint8_t bit = (uint8_t)(0x80 >> (g->left + col));
          if (!((g->fill[row] | g->line[row]) & bit)) continue;
          FillRect(cx + col * scale, y + (row - 1) * scale, scale, scale,
                   (g->fill[row] & bit) ? color : outline);
        }
    }
    cx += GlyphAdvance(c) * scale;
  }
}

static void DrawText(const char *text, int x, int y, uint32_t color,
                     int scale) {
  DrawTextOutlined(text, x, y, color, color & 0xff000000u, scale);
}

static void DrawImage(const Image *img, int x, int y, int scale, bool flip) {
  for (int iy = 0; iy < img->h; iy++)
    for (int ix = 0; ix < img->w; ix++) {
      const uint32_t p = img->px[iy * img->w + (flip ? img->w - 1 - ix : ix)];
      const uint32_t a = p >> 24;
      if (!a) continue;
      const uint32_t color = ((255u - a) << 24) | (p & 0xffffff);
      FillRect(x + ix * scale, y + iy * scale, scale, scale, color);
    }
}

/* ------------------------------------------------------------------------ */
/* Lua API                                                                   */

static uint32_t CheckColor(lua_State *L, int idx, uint32_t fallback) {
  if (lua_isnoneornil(L, idx)) return fallback;
  return (uint32_t)luaL_checkinteger(L, idx);
}

static void RequireCanvas(lua_State *L) {
  if (!s_canvas.active)
    luaL_error(L, "hud.* drawing only works inside HOOK_ON_HUD_RENDER");
}

static int L_HookEvent(lua_State *L) {
  Mod *m = ModOf(L);
  const lua_Integer hook = luaL_checkinteger(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  if (hook < 0 || hook >= kHookCount) return luaL_error(L, "unknown hook %d", (int)hook);
  if (m->hook_count[hook] >= kMaxHooks) return luaL_error(L, "too many hooks");
  lua_pushvalue(L, 2);
  m->hooks[hook][m->hook_count[hook]++] = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static int L_Print(lua_State *L) {
  Mod *m = ModOf(L);
  const int n = lua_gettop(L); /* before buffinit, which may push a box */
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (int i = 1; i <= n; i++) {
    if (i > 1) luaL_addchar(&b, '\t');
    luaL_tolstring(L, i, NULL);
    luaL_addvalue(&b); /* the only safe way to add a value pushed on top */
  }
  luaL_pushresult(&b);
  fprintf(stderr, "[mod %s] %s\n", m->id, lua_tostring(L, -1));
  ConsoleLog("[%s] %s", m->id, lua_tostring(L, -1));
  return 0;
}

static int L_Notify(lua_State *L) {
  Dkc1ModsNotify(luaL_checkstring(L, 1));
  return 0;
}

static int L_Require(lua_State *L) {
  Mod *m = ModOf(L);
  const char *name = luaL_checkstring(L, 1);
  for (const char *p = name; *p; p++)
    if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '.' || *p == '-'))
      return luaL_error(L, "invalid module name '%s'", name);
  lua_getfield(L, LUA_REGISTRYINDEX, "dkc1_loaded");
  lua_getfield(L, -1, name);
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 1);
  char rel[256], path[1400];
  CopyString(rel, sizeof rel, name);
  for (char *p = rel; *p; p++) if (*p == '.') *p = '/';
  snprintf(path, sizeof path, "%s/%s.lua", m->dir, rel);
  if (luaL_loadfilex(L, path, "t") != LUA_OK) return lua_error(L);
  lua_pushstring(L, name);
  lua_call(L, 1, 1);
  if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushboolean(L, 1); }
  lua_pushvalue(L, -1);
  lua_setfield(L, -3, name);
  return 1;
}

static int L_Load(lua_State *L) {
  /* Text chunks only: precompiled bytecode can break out of the sandbox. */
  size_t len;
  const char *code = luaL_checklstring(L, 1, &len);
  const char *chunk = luaL_optstring(L, 2, "=(load)");
  if (luaL_loadbufferx(L, code, len, chunk, "t") != LUA_OK) {
    lua_pushnil(L);
    lua_insert(L, -2);
    return 2;
  }
  return 1;
}

/* memory.* ---------------------------------------------------------------- */

static uint32_t CheckWram(lua_State *L, int idx, int size) {
  const lua_Integer a = luaL_checkinteger(L, idx);
  lua_Integer off = -1;
  if (a >= 0 && a < 0x20000) off = a;
  else if (a >= 0x7e0000 && a <= 0x7fffff) off = a - 0x7e0000;
  else if ((a & 0xffff) < 0x2000 && (((a >> 16) & 0x7f) < 0x40))
    off = a & 0x1fff; /* low-RAM mirror in banks $00-$3F/$80-$BF */
  if (off < 0 || off + size > 0x20000) {
    char msg[64];
    snprintf(msg, sizeof msg, "address $%06X is not WRAM", (unsigned)a);
    luaL_error(L, "%s", msg);
  }
  return (uint32_t)off;
}

static int L_ReadU8(lua_State *L) { lua_pushinteger(L, g_ram[CheckWram(L, 1, 1)]); return 1; }
static int L_ReadS8(lua_State *L) { lua_pushinteger(L, (int8_t)g_ram[CheckWram(L, 1, 1)]); return 1; }
static int L_ReadU16(lua_State *L) { lua_pushinteger(L, Read16(CheckWram(L, 1, 2))); return 1; }
static int L_ReadS16(lua_State *L) { lua_pushinteger(L, (int16_t)Read16(CheckWram(L, 1, 2))); return 1; }
static int L_ReadU24(lua_State *L) {
  const uint32_t o = CheckWram(L, 1, 3);
  lua_pushinteger(L, g_ram[o] | g_ram[o + 1] << 8 | g_ram[o + 2] << 16);
  return 1;
}
static int L_WriteU8(lua_State *L) {
  s_game_writes++;
  g_ram[CheckWram(L, 1, 1)] = (uint8_t)luaL_checkinteger(L, 2);
  return 0;
}
static int L_WriteU16(lua_State *L) {
  Write16(CheckWram(L, 1, 2), (uint16_t)luaL_checkinteger(L, 2));
  return 0;
}
static int L_ReadBytes(lua_State *L) {
  const lua_Integer n = luaL_checkinteger(L, 2);
  if (n < 0 || n > 0x20000) return luaL_error(L, "bad length");
  const uint32_t o = CheckWram(L, 1, (int)n);
  lua_pushlstring(L, (const char *)g_ram + o, (size_t)n);
  return 1;
}
static int L_WriteBytes(lua_State *L) {
  size_t n;
  const char *s = luaL_checklstring(L, 2, &n);
  const uint32_t o = CheckWram(L, 1, (int)n);
  s_game_writes++;
  memcpy(g_ram + o, s, n);
  return 0;
}

/* rom.* ------------------------------------------------------------------- */

static size_t CheckRom(lua_State *L, int idx) {
  if (!s_config.rom || !s_config.rom_size) luaL_error(L, "no ROM loaded");
  const lua_Integer a = luaL_checkinteger(L, idx);
  /* DKC is HiROM: banks $C0-$FF (and $40-$7D) map linearly; $00-$3F and
   * $80-$BF expose the upper halves. */
  const uint32_t bank = (uint32_t)(a >> 16) & 0xff, addr = (uint32_t)a & 0xffff;
  if ((bank & 0x7f) < 0x40 && addr < 0x8000) {
    char msg[64];
    snprintf(msg, sizeof msg, "$%06X is not ROM", (unsigned)a);
    luaL_error(L, "%s", msg);
  }
  return (((bank & 0x3f) << 16) | addr) % s_config.rom_size;
}
static int L_RomU8(lua_State *L) { lua_pushinteger(L, s_config.rom[CheckRom(L, 1)]); return 1; }
static int L_RomU16(lua_State *L) {
  const size_t o = CheckRom(L, 1);
  lua_pushinteger(L, s_config.rom[o] | s_config.rom[(o + 1) % s_config.rom_size] << 8);
  return 1;
}
static int L_RomSize(lua_State *L) { lua_pushinteger(L, (lua_Integer)s_config.rom_size); return 1; }

/* ppu.* ------------------------------------------------------------------- */

static int L_GetColor(lua_State *L) {
  const lua_Integer i = luaL_checkinteger(L, 1);
  luaL_argcheck(L, i >= 0 && i < 256, 1, "colour index 0..255");
  const uint16_t c = g_ppu->cgram[i];
  lua_pushinteger(L, c & 31);
  lua_pushinteger(L, (c >> 5) & 31);
  lua_pushinteger(L, (c >> 10) & 31);
  return 3;
}
static int L_SetColor(lua_State *L) {
  const lua_Integer i = luaL_checkinteger(L, 1);
  luaL_argcheck(L, i >= 0 && i < 256, 1, "colour index 0..255");
  const int r = (int)luaL_checkinteger(L, 2) & 31;
  const int g = (int)luaL_checkinteger(L, 3) & 31;
  const int b = (int)luaL_checkinteger(L, 4) & 31;
  g_ppu->cgram[i] = (uint16_t)(r | g << 5 | b << 10);
  return 0;
}
static int L_Scroll(lua_State *L) {
  const lua_Integer layer = luaL_optinteger(L, 1, 1);
  luaL_argcheck(L, layer >= 1 && layer <= 4, 1, "BG layer 1..4");
  lua_pushinteger(L, g_ppu->hScroll[layer - 1] & 0x3ff);
  lua_pushinteger(L, g_ppu->vScroll[layer - 1] & 0x3ff);
  return 2;
}
static int L_ReadVram(lua_State *L) {
  const lua_Integer w = luaL_checkinteger(L, 1);
  luaL_argcheck(L, w >= 0 && w < 0x8000, 1, "VRAM word 0..0x7FFF");
  lua_pushinteger(L, g_ppu->vram[w]);
  return 1;
}
static int L_WriteVram(lua_State *L) {
  const lua_Integer w = luaL_checkinteger(L, 1);
  luaL_argcheck(L, w >= 0 && w < 0x8000, 1, "VRAM word 0..0x7FFF");
  g_ppu->vram[w] = (uint16_t)luaL_checkinteger(L, 2);
  return 0;
}

/* input.* ----------------------------------------------------------------- */

static int CheckPlayer(lua_State *L, int idx) {
  const lua_Integer p = luaL_optinteger(L, idx, 1);
  luaL_argcheck(L, p == 1 || p == 2, idx, "player 1 or 2");
  return (int)(p - 1) * 12;
}
static int L_Held(lua_State *L) {
  lua_pushinteger(L, (s_input_now >> CheckPlayer(L, 1)) & 0xfff);
  return 1;
}
static int L_Pressed(lua_State *L) {
  const int sh = CheckPlayer(L, 1);
  lua_pushinteger(L, ((s_input_now & ~s_input_prev) >> sh) & 0xfff);
  return 1;
}

/* dkc.* ------------------------------------------------------------------- */

static int L_Frame(lua_State *L) { lua_pushinteger(L, snes_frame_counter); return 1; }
static int L_Bananas(lua_State *L) { lua_pushinteger(L, Read16(0x057b)); return 1; }
static int L_SetBananas(lua_State *L) {
  const lua_Integer v = luaL_checkinteger(L, 1);
  luaL_argcheck(L, v >= 0 && v <= 999, 1, "0..999");
  Write16(0x057b, (uint16_t)v);
  return 0;
}
static int L_Lives(lua_State *L) { lua_pushinteger(L, (int16_t)Read16(0x0575)); return 1; }
static int L_SetLives(lua_State *L) {
  const lua_Integer v = luaL_checkinteger(L, 1);
  luaL_argcheck(L, v >= 0 && v <= 99, 1, "0..99");
  Write16(0x0575, (uint16_t)v);
  Write16(0x0577, (uint16_t)v);
  return 0;
}
static int L_Kong(lua_State *L) { lua_pushinteger(L, Read16(0x056f)); return 1; }
static int L_Letters(lua_State *L) { lua_pushinteger(L, Read16(0x057f)); return 1; }
static int L_SetLetters(lua_State *L) {
  Write16(0x057f, (uint16_t)(luaL_checkinteger(L, 1) & 0x0f));
  return 0;
}
static int L_Camera(lua_State *L) {
  lua_pushinteger(L, Read16(0x088b));
  lua_pushinteger(L, Read16(0x0895));
  return 2;
}
static int L_Level(lua_State *L) {
  if (s_session.active) lua_pushinteger(L, s_session.level);
  else lua_pushnil(L);
  return 1;
}
static int L_Area(lua_State *L) { lua_pushinteger(L, Read16(0x003e)); return 1; }
static int L_InLevel(lua_State *L) {
  lua_pushboolean(L, s_session.active && g_ram[0x00d5] != 0);
  return 1;
}
static int L_LevelFrames(lua_State *L) {
  lua_pushinteger(L, s_session.active ? (lua_Integer)s_session.frames : 0);
  return 1;
}
static void PushEntrance(lua_State *L, const EntranceInfo *e) {
  lua_createtable(L, 0, 8);
  lua_pushinteger(L, e->id);
  lua_setfield(L, -2, "id");
  if (e->level != 0xffff) {
    lua_pushinteger(L, e->level);
    lua_setfield(L, -2, "level");
  }
  lua_pushstring(L, e->kind);
  lua_setfield(L, -2, "kind");
  lua_pushinteger(L, e->world);
  lua_setfield(L, -2, "world");
  lua_pushstring(L, kWorldNames[e->world]);
  lua_setfield(L, -2, "world_name");
  lua_pushstring(L, e->name);
  lua_setfield(L, -2, "name");
  lua_pushstring(L, e->raw);
  lua_setfield(L, -2, "raw");
}

static int L_EntranceInfo(lua_State *L) {
  const lua_Integer id =
      lua_isnoneornil(L, 1) ? Read16(0x003e) : luaL_checkinteger(L, 1);
  const EntranceInfo *e = id >= 0 && id <= 0xff ? FindEntrance((unsigned)id) : NULL;
  if (e) PushEntrance(L, e);
  else lua_pushnil(L);
  return 1;
}

static int L_LevelName(lua_State *L) {
  lua_Integer id;
  if (!lua_isnoneornil(L, 1)) id = luaL_checkinteger(L, 1);
  else if (s_session.active) id = s_session.level;
  else { lua_pushnil(L); return 1; }
  const EntranceInfo *e = id >= 0 && id <= 0xff ? FindEntrance((unsigned)id) : NULL;
  if (e && (e->level != 0xffff || !strcmp(e->kind, "bonus"))) lua_pushstring(L, e->name);
  else lua_pushnil(L);
  return 1;
}

/* Every level in the game's order: {id, name, world, world_name}. */
static int L_Levels(lua_State *L) {
  lua_newtable(L);
  int n = 0;
  for (int order = 1; order <= 64; order++)
    for (size_t i = 0; i < sizeof kEntrances / sizeof *kEntrances; i++) {
      const EntranceInfo *e = &kEntrances[i];
      if (e->order != order) continue;
      PushEntrance(L, e);
      lua_rawseti(L, -2, ++n);
    }
  return 1;
}

/* dkc.warp_next(entrance | nil) -> true | nil, reason */
static int L_WarpNext(lua_State *L) {
  if (lua_isnoneornil(L, 1)) {
    s_warp_next = 0;
    lua_pushboolean(L, 1);
    return 1;
  }
  const lua_Integer id = luaL_checkinteger(L, 1);
  const EntranceInfo *e = id >= 0 && id <= 0xffff ? FindEntrance((unsigned)id) : NULL;
  if (!e || (strcmp(e->kind, "main") != 0 && strcmp(e->kind, "checkpoint") != 0)) {
    lua_pushnil(L);
    lua_pushstring(L, "not the main or checkpoint entrance of a level");
    return 2;
  }
  s_warp_next = (uint16_t)id;
  lua_pushboolean(L, 1);
  return 1;
}

static int L_LevelStart(lua_State *L) {
  if (s_session.active) lua_pushstring(L, StartKind(s_session.start));
  else lua_pushnil(L);
  return 1;
}

static int L_GameMode(lua_State *L) { lua_pushinteger(L, Read16(0x0032)); return 1; }

static const struct { const char *field; uint32_t base; bool is_signed; } kActorView[] = {
  {"id", 0x0d45, false},  {"x", 0x0b19, false},     {"y", 0x0bc1, false},
  {"vx", 0x0e89, true},   {"vy", 0x0ef1, true},     {"anim", 0x10d1, false},
  {"pose", 0x0d11, false}, {"flags", 0x0c69, false}, {"state", 0x1029, false},
};

static bool ValidSlot(lua_Integer slot) {
  return slot >= kActorFirst && slot <= kActorLast && !(slot & 1);
}

static const char *const kSpriteNames[0x79] = {
#include "dkc1_mod_sprites.inc"
};

static const char *SpriteName(unsigned id) {
  return id < sizeof kSpriteNames / sizeof *kSpriteNames && kSpriteNames[id]
             ? kSpriteNames[id] : NULL;
}

static void PushActor(lua_State *L, int slot) {
  lua_createtable(L, 0, 11);
  lua_pushinteger(L, slot);
  lua_setfield(L, -2, "slot");
  for (size_t i = 0; i < sizeof kActorView / sizeof *kActorView; i++) {
    const uint16_t v = Read16(kActorView[i].base + (uint32_t)slot);
    lua_pushinteger(L, kActorView[i].is_signed ? (int16_t)v : v);
    lua_setfield(L, -2, kActorView[i].field);
  }
  const char *name = SpriteName(Read16(0x0d45 + (uint32_t)slot));
  if (name) {
    lua_pushstring(L, name);
    lua_setfield(L, -2, "name");
  }
}

static int L_SpriteName(lua_State *L) {
  const lua_Integer id = luaL_checkinteger(L, 1);
  const char *name = id >= 0 ? SpriteName((unsigned)id) : NULL;
  if (name) lua_pushstring(L, name);
  else lua_pushnil(L);
  return 1;
}

/* A sprite id from a number or a name ("gnawty", "Kritter"), or -1. */
static int SpriteArg(lua_State *L, int arg) {
  if (lua_type(L, arg) == LUA_TNUMBER) {
    const lua_Integer id = luaL_checkinteger(L, arg);
    return id >= 0 && id < (lua_Integer)(sizeof kSpriteNames / sizeof *kSpriteNames) ? (int)id : -1;
  }
  const char *name = luaL_checkstring(L, arg);
  for (int id = 0; id < (int)(sizeof kSpriteNames / sizeof *kSpriteNames); id++) {
    const char *known = kSpriteNames[id];
    if (!known) continue;
    size_t i = 0;
    while (known[i] && name[i] && tolower((unsigned char)known[i]) == tolower((unsigned char)name[i])) i++;
    if (!known[i] && !name[i]) return id;
  }
  return -1;
}

/* dkc.spawn(sprite, x, y [, initializer]) -> slot | nil, reason */
static int L_Spawn(lua_State *L) {
  const int sprite = SpriteArg(L, 1);
  const lua_Integer x = luaL_checkinteger(L, 2), y = luaL_checkinteger(L, 3);
  uint16_t init = 0;
  if (!lua_isnoneornil(L, 4)) {
    const lua_Integer v = luaL_checkinteger(L, 4);
    init = v >= 0x8000 && v <= 0xffff ? (uint16_t)v : 0;
    if (!init || Dkc1SpawnInitializerSprite(init) != sprite) {
      lua_pushnil(L);
      lua_pushstring(L, "unknown initializer for that sprite");
      return 2;
    }
  } else if (sprite >= 0) {
    init = Dkc1SpawnDefaultInitializer((unsigned)sprite);
  }
  const char *why = NULL;
  if (sprite < 0) why = "unknown sprite";
  else if (!init) why = "no level places that sprite";
  else if (!s_session.active || !g_ram[0x00d5]) why = "not in a level";
  else if (x < 0 || x > 0xffff || y < -0x8000 || y > 0xffff) why = "position out of range";
  if (!why) {
    s_game_writes++;
    const int slot = Dkc1SpawnActor(init, (uint16_t)x, (uint16_t)y);
    if (slot >= 0) {
      lua_pushinteger(L, slot);
      return 1;
    }
    why = "no free actor slot";
  }
  lua_pushnil(L);
  lua_pushstring(L, why);
  return 2;
}

/* dkc.spawnable() -> { {id=, name=, initializer=}, ... } */
static int L_Spawnable(lua_State *L) {
  uint8_t ids[0x79];
  const int count = Dkc1SpawnSprites(ids, (int)sizeof ids);
  lua_createtable(L, count, 0);
  for (int i = 0; i < count; i++) {
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, ids[i]);
    lua_setfield(L, -2, "id");
    const char *name = SpriteName(ids[i]);
    if (name) {
      lua_pushstring(L, name);
      lua_setfield(L, -2, "name");
    }
    lua_pushinteger(L, Dkc1SpawnDefaultInitializer(ids[i]));
    lua_setfield(L, -2, "initializer");
    lua_rawseti(L, -2, i + 1);
  }
  return 1;
}

static int L_Riding(lua_State *L) {
  if (s_actors.valid && s_actors.riding) lua_pushinteger(L, s_actors.riding);
  else lua_pushnil(L);
  return 1;
}

static int L_AnimalTokens(lua_State *L) {
  static const char *const names[4] = {"winky", "expresso", "rambi", "enguarde"};
  lua_createtable(L, 0, 4);
  for (int b = 0; b < 4; b++) {
    lua_pushinteger(L, g_ram[0x0571 + b]);
    lua_setfield(L, -2, names[b]);
  }
  return 1;
}

static int L_Actor(lua_State *L) {
  const lua_Integer slot = luaL_checkinteger(L, 1);
  if (!ValidSlot(slot)) { lua_pushnil(L); return 1; }
  PushActor(L, (int)slot);
  return 1;
}

static int L_Actors(lua_State *L) {
  lua_newtable(L);
  int n = 0;
  for (int slot = kActorFirst; slot <= kActorLast; slot += kActorStep)
    if (Read16(0x0d45 + (uint32_t)slot) != 0) {
      PushActor(L, slot);
      lua_rawseti(L, -2, ++n);
    }
  return 1;
}

/* The Kong under control: $056F is 1 for Donkey and 2 for Diddy, which are
 * actor ids 1 and 2. */
static int PlayerSlot(void) {
  const uint16_t want = Read16(0x056f);
  int fallback = -1;
  for (int slot = kActorFirst; slot <= kActorLast; slot += kActorStep) {
    const uint16_t id = Read16(0x0d45 + (uint32_t)slot);
    if (id == want) return slot;
    if ((id == 1 || id == 2) && fallback < 0) fallback = slot;
  }
  return fallback;
}

static int L_Player(lua_State *L) {
  const int slot = PlayerSlot();
  if (slot < 0) { lua_pushnil(L); return 1; }
  PushActor(L, slot);
  return 1;
}

static int L_SetActor(lua_State *L) {
  const lua_Integer slot = luaL_checkinteger(L, 1);
  const char *field = luaL_checkstring(L, 2);
  const lua_Integer value = luaL_checkinteger(L, 3);
  luaL_argcheck(L, ValidSlot(slot), 1, "actor slot is an even offset $02..$32");
  for (size_t i = 0; i < sizeof kActorView / sizeof *kActorView; i++)
    if (strcmp(kActorView[i].field, field) == 0) {
      Write16(kActorView[i].base + (uint32_t)slot, (uint16_t)value);
      return 0;
    }
  for (size_t i = 0; i < sizeof kDkc1ModActorFields / sizeof *kDkc1ModActorFields; i++)
    if (strcmp(kDkc1ModActorFields[i].name, field) == 0) {
      Write16(kDkc1ModActorFields[i].base + (uint32_t)slot, (uint16_t)value);
      return 0;
    }
  return luaL_error(L, "unknown actor field '%s'", field);
}

/* Actor X runs with the camera. Actor Y grows upward from a per-level base
 * held in $4A ($0200 on land, $7000 in the water levels) while the camera Y
 * ($0895) grows downward: the game's own sprite code (80:A1C0) draws at
 * $4A - Y - $0895. The 2-pixel lift matches the ghost art's anchor, as
 * measured on Jungle Hijinxs. 16-bit wrapping arithmetic, as in the game. */
static int WorldToScreenY(int y) {
  return (int16_t)(uint16_t)(Read16(0x004a) - 2 - y - Read16(0x0895));
}

static int L_WorldToScreen(lua_State *L) {
  const lua_Integer x = luaL_checkinteger(L, 1);
  const lua_Integer y = luaL_checkinteger(L, 2);
  const int extra = (Dkc1VideoWidth() - 256) / 2;
  lua_pushinteger(L, x - Read16(0x088b) + extra);
  lua_pushinteger(L, WorldToScreenY((int)y));
  return 2;
}

/* Near a level wall the wide picture is slid sideways; world_to_screen does
 * not include that. On screen: world_to_screen x minus this. */
static int L_ViewShift(lua_State *L) {
  lua_pushinteger(L, Dkc1VideoPresentationBias());
  return 1;
}

/* hud.* ------------------------------------------------------------------- */

static int L_HudWidth(lua_State *L) {
  lua_pushinteger(L, s_canvas.active ? s_canvas.w : Dkc1VideoWidth());
  return 1;
}
static int L_HudHeight(lua_State *L) { lua_pushinteger(L, kFrameHeight); return 1; }
static int L_Rgba(lua_State *L) {
  const uint32_t r = (uint32_t)luaL_checkinteger(L, 1) & 255;
  const uint32_t g = (uint32_t)luaL_checkinteger(L, 2) & 255;
  const uint32_t b = (uint32_t)luaL_checkinteger(L, 3) & 255;
  const uint32_t a = (uint32_t)luaL_optinteger(L, 4, 255) & 255;
  lua_pushinteger(L, (lua_Integer)(((255u - a) << 24) | r << 16 | g << 8 | b));
  return 1;
}
static int L_Rect(lua_State *L) {
  RequireCanvas(L);
  FillRect((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
           (int)luaL_checkinteger(L, 3), (int)luaL_checkinteger(L, 4),
           CheckColor(L, 5, 0xffffff));
  return 0;
}
static int L_RectOutline(lua_State *L) {
  RequireCanvas(L);
  const int x = (int)luaL_checkinteger(L, 1), y = (int)luaL_checkinteger(L, 2);
  const int w = (int)luaL_checkinteger(L, 3), h = (int)luaL_checkinteger(L, 4);
  const uint32_t c = CheckColor(L, 5, 0xffffff);
  FillRect(x, y, w, 1, c);
  FillRect(x, y + h - 1, w, 1, c);
  FillRect(x, y + 1, 1, h - 2, c);
  FillRect(x + w - 1, y + 1, 1, h - 2, c);
  return 0;
}
static int L_Pixel(lua_State *L) {
  RequireCanvas(L);
  BlendPixel((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
             CheckColor(L, 3, 0xffffff));
  return 0;
}
static int L_Text(lua_State *L) {
  RequireCanvas(L);
  const char *text = luaL_checkstring(L, 1);
  const int x = (int)luaL_checkinteger(L, 2), y = (int)luaL_checkinteger(L, 3);
  const uint32_t color = CheckColor(L, 4, 0xffffff);
  const int scale = (int)luaL_optinteger(L, 5, 1);
  luaL_argcheck(L, scale >= 1 && scale <= 8, 5, "scale 1..8");
  s_classic_text = ModOf(L)->classic_font;
  if (!lua_isnoneornil(L, 6)) {
    const uint32_t shadow = CheckColor(L, 6, 0);
    DrawTextOutlined(text, x + 1, y + 1, shadow, shadow, scale);
  }
  DrawText(text, x, y, color, scale);
  lua_pushinteger(L, TextWidth(text, scale));
  s_classic_text = false;
  return 1;
}
static int L_Measure(lua_State *L) {
  const char *text = luaL_checkstring(L, 1);
  const int scale = (int)luaL_optinteger(L, 2, 1);
  s_classic_text = ModOf(L)->classic_font;
  lua_pushinteger(L, TextWidth(text, scale));
  lua_pushinteger(L, TextLines(text) * kDkc1ModFontHeight * scale);
  s_classic_text = false;
  return 2;
}
/* hud.font("game" | "classic"): which font this mod's hud.text uses.
 * Returns the font now in use; with no argument it only reports it. */
static int L_Font(lua_State *L) {
  Mod *m = ModOf(L);
  if (!lua_isnoneornil(L, 1)) {
    const char *name = luaL_checkstring(L, 1);
    if (strcmp(name, "game") == 0) m->classic_font = false;
    else if (strcmp(name, "classic") == 0) m->classic_font = true;
    else return luaL_argerror(L, 1, "\"game\" or \"classic\"");
  }
  lua_pushstring(L, m->classic_font || !Dkc1GameFontReady() ? "classic" : "game");
  return 1;
}
static int L_LoadImage(lua_State *L) {
  Mod *m = ModOf(L);
  const char *name = luaL_checkstring(L, 1);
  if (strstr(name, "..")) return luaL_error(L, "image paths stay inside the mod folder");
  if (m->image_count >= kMaxImages) return luaL_error(L, "too many images");
  char path[1400];
  snprintf(path, sizeof path, "%s/%s", m->dir, name);
  int w, h, n;
  unsigned char *data = stbi_load(path, &w, &h, &n, 4);
  /* Built-in modes draw from the ROM what is not in their folder: the
   * golden banana is the game's giant banana recoloured gold. */
  if (!data && m->builtin && !strcmp(name, "golden_banana.png")) {
    uint32_t *px;
    if (!Dkc1GoldenBananaSheet(&px, &w, &h)) return luaL_error(L, "no ROM for '%s'", name);
    Image *img = &m->images[m->image_count];
    img->w = w;
    img->h = h;
    img->px = px;
    lua_pushinteger(L, ++m->image_count);
    return 1;
  }
  if (!data) return luaL_error(L, "cannot load image '%s': %s", name, stbi_failure_reason());
  if (w > 1024 || h > 1024) {
    stbi_image_free(data);
    return luaL_error(L, "image '%s' is larger than 1024x1024", name);
  }
  Image *img = &m->images[m->image_count];
  img->w = w;
  img->h = h;
  img->px = malloc((size_t)w * h * 4);
  for (int i = 0; i < w * h; i++) {
    const unsigned char *p = data + i * 4;
    img->px[i] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
  }
  stbi_image_free(data);
  lua_pushinteger(L, ++m->image_count);
  return 1;
}
static Image *CheckImage(lua_State *L, int idx) {
  Mod *m = ModOf(L);
  const lua_Integer h = luaL_checkinteger(L, idx);
  luaL_argcheck(L, h >= 1 && h <= m->image_count, idx, "not an image handle");
  return &m->images[h - 1];
}
static int L_Image(lua_State *L) {
  RequireCanvas(L);
  const Image *img = CheckImage(L, 1);
  const int scale = (int)luaL_optinteger(L, 4, 1);
  luaL_argcheck(L, scale >= 1 && scale <= 8, 4, "scale 1..8");
  DrawImage(img, (int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3),
            scale, lua_toboolean(L, 5));
  return 0;
}
static int L_ImageSize(lua_State *L) {
  const Image *img = CheckImage(L, 1);
  lua_pushinteger(L, img->w);
  lua_pushinteger(L, img->h);
  return 2;
}

/* mod_storage_* ----------------------------------------------------------- */

static int L_StorageSave(lua_State *L) {
  const char *key = luaL_checkstring(L, 1);
  luaL_argcheck(L, strlen(key) > 0 && strlen(key) < 64 && !strchr(key, '=') &&
                   !strchr(key, '\n'), 1, "key: 1-63 chars, no '=' or newline");
  const char *value = luaL_tolstring(L, 2, NULL);
  lua_pushboolean(L, StorageSet(ModOf(L), key, value));
  return 1;
}
static int L_StorageLoad(lua_State *L) {
  StorageEntry *e = StorageFind(ModOf(L), luaL_checkstring(L, 1));
  if (e) lua_pushstring(L, e->value);
  else lua_pushnil(L);
  return 1;
}
static int L_StorageLoadNumber(lua_State *L) {
  StorageEntry *e = StorageFind(ModOf(L), luaL_checkstring(L, 1));
  if (e && lua_stringtonumber(L, e->value)) return 1;
  lua_pushnil(L);
  return 1;
}
static int L_StorageLoadBool(lua_State *L) {
  StorageEntry *e = StorageFind(ModOf(L), luaL_checkstring(L, 1));
  if (!e) lua_pushnil(L);
  else lua_pushboolean(L, strcmp(e->value, "true") == 0 || strcmp(e->value, "1") == 0);
  return 1;
}
static int L_StorageRemove(lua_State *L) {
  StorageRemove(ModOf(L), luaL_checkstring(L, 1));
  return 0;
}

/* hook_mod_menu_* --------------------------------------------------------- */

static Option *NewOption(lua_State *L, OptionKind kind, int fn_index) {
  Mod *m = ModOf(L);
  if (m->option_count >= kMaxOptions) luaL_error(L, "too many menu options");
  luaL_checktype(L, fn_index, LUA_TFUNCTION);
  Option *o = &m->options[m->option_count++];
  memset(o, 0, sizeof *o);
  o->kind = kind;
  CopyString(o->name, sizeof o->name, luaL_checkstring(L, 1));
  lua_pushvalue(L, fn_index);
  o->ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return o;
}

static void OptionKey(const Option *o, char *key, size_t size) {
  snprintf(key, size, "menu:%.56s", o->name);
}

/* Restores a saved menu value and hands it to the mod once at load. */
static void OptionRestore(lua_State *L, Option *o) {
  char key[64];
  OptionKey(o, key, sizeof key);
  StorageEntry *e = StorageFind(ModOf(L), key);
  if (e) {
    int v = atoi(e->value);
    if (o->kind == kOptSlider) v = v < o->min ? o->min : v > o->max ? o->max : v;
    else v = v != 0;
    o->value = v;
  }
  lua_rawgeti(L, LUA_REGISTRYINDEX, o->ref);
  if (o->kind == kOptCheckbox) lua_pushboolean(L, o->value);
  else lua_pushinteger(L, o->value);
  lua_call(L, 1, 0);
}

static int L_MenuCheckbox(lua_State *L) {
  Option *o = NewOption(L, kOptCheckbox, 3);
  o->value = lua_toboolean(L, 2);
  OptionRestore(L, o);
  return 0;
}
static int L_MenuSlider(lua_State *L) {
  Option *o = NewOption(L, kOptSlider, 5);
  o->value = (int)luaL_checkinteger(L, 2);
  o->min = (int)luaL_checkinteger(L, 3);
  o->max = (int)luaL_checkinteger(L, 4);
  luaL_argcheck(L, o->min < o->max, 3, "min must be below max");
  OptionRestore(L, o);
  return 0;
}
static int L_MenuButton(lua_State *L) {
  NewOption(L, kOptButton, 2);
  return 0;
}

/* Registration ------------------------------------------------------------ */

static void SetFuncs(lua_State *L, const char *table, const luaL_Reg *funcs) {
  if (table) {
    lua_newtable(L);
    luaL_setfuncs(L, funcs, 0);
    lua_setglobal(L, table);
  } else {
    lua_pushglobaltable(L);
    luaL_setfuncs(L, funcs, 0);
    lua_pop(L, 1);
  }
}

static void RegisterExtraApi(lua_State *L);

/* ------------------------------------------------------------------------ */
/* Online ghosts (dkc1_net.c carries the packets, dkc1_ghost.c the art)      */

static char s_net_name[kDkc1NetNameMax + 1] = "Player";
static Dkc1NetPlayerState s_net_local;
/* DKC1_NET_SELF_GHOST=N: draws our own Kong as a ghost N pixels to the
 * right, to check the ghost art against the real sprite. */
static bool s_self_ghost;
static int s_self_ghost_dx;
static const uint32_t kGhostColors[kDkc1NetMaxPlayers] = {
  0xffd040, 0x50c8ff, 0x70ff70, 0xff80d0, 0xff9040, 0xb090ff,
  0x40e0d0, 0xf0f0f0, 0xff5050, 0xa0e040, 0x8098ff, 0xffb0b0,
  0xe0c080, 0x60ffb0, 0xd070ff, 0xc0c0c0};

/* What each Kong wears, as set by net.skin(): sent with our position. */
static struct {
  const Mod *owner; /* NULL: the game's own Kong */
  char id[kDkc1NetSkinMax + 1];
  uint16_t frame;
  int16_t dx, dy;
  uint8_t flip;
} s_skin[2]; /* Donkey, Diddy */

static void SkinRelease(const Mod *m) {
  if (s_screens_owner == m) {
    s_screens_owner = NULL;
    Dkc1ScreensSetViewing(false);
  }
  for (int k = 0; k < 2; k++)
    if (s_skin[k].owner == m) memset(&s_skin[k], 0, sizeof s_skin[k]);
}

static uint16_t ActorPalette(uint32_t slot) {
  /* $0C69: YXPPCCCT; $1AD3: the palette pointer in each sprite palette. */
  return Read16(0x1ad3 + (uint32_t)((Read16(0x0c69 + slot) >> 9) & 7) * 2);
}
static bool KongPalette(uint16_t p) {
  return p == 0x849a || p == 0x84b8 || p == 0x8422 || p == 0x8440;
}

/* On an animal buddy the game swaps graphics: the Kong's actor draws the
 * animal and the animal's actor draws the Kong. In a mine cart the cart is an
 * actor of its own, drawn over him. */
static void NetLocalRide(Dkc1NetPlayerState *st, uint32_t own) {
  enum { kMineCart = 0x51 };
  for (uint32_t slot = kActorFirst; slot <= kActorLast; slot += kActorStep) {
    const uint16_t id = Read16(0x0d45 + slot), anim = Read16(0x10d1 + slot);
    const int dx = (int16_t)(Read16(0x0b19 + slot) - st->x);
    const int dy = (int16_t)(Read16(0x0bc1 + slot) - st->y);
    if (id >= 0x09 && id <= 0x0c) {
      const bool rides = anim == 0x1b || anim == 0x1c || anim == 0x1d || anim == 0x5b ||
                         anim == 0x83 || anim == 0x84 || anim == 0x85 || anim == 0xc3 ||
                         (KongPalette(ActorPalette(slot)) && !KongPalette(ActorPalette(own)));
      if (!rides) continue;
      st->has_prop = 1;
      st->prop_pose = st->pose;
      st->prop_palette = st->palette;
      st->prop_flip = st->facing_left;
      st->pose = Read16(0x0d11 + slot);
      st->palette = ActorPalette(slot);
      st->facing_left = (Read16(0x0c69 + slot) & 0x4000) != 0;
      st->kong_dx = (int16_t)dx;
      st->kong_dy = (int16_t)dy;
      return;
    }
    const bool seated = st->kong == 2 ? st->pose >= 3764 && st->pose <= 3840
                                      : st->pose >= 1732 && st->pose <= 1808;
    if (id == kMineCart && seated && abs(dx) < 40 && abs(dy) < 40) {
      st->has_prop = st->prop_front = 1;
      st->prop_pose = Read16(0x0d11 + slot);
      st->prop_palette = ActorPalette(slot);
      st->prop_flip = (Read16(0x0c69 + slot) & 0x4000) != 0;
      st->prop_dx = (int16_t)dx;
      st->prop_dy = (int16_t)dy;
      return;
    }
  }
}

static void NetLocalState(Dkc1NetPlayerState *st) {
  memset(st, 0, sizeof *st);
  st->entrance = Read16(0x003e);
  const int slot = g_ram[0x00d5] ? PlayerSlot() : -1;
  if (slot < 0) return;
  st->in_level = 1;
  st->x = Read16(0x0b19 + (uint32_t)slot);
  st->y = Read16(0x0bc1 + (uint32_t)slot);
  st->pose = Read16(0x0d11 + (uint32_t)slot);
  st->facing_left = (Read16(0x0c69 + (uint32_t)slot) & 0x4000) != 0;
  st->kong = (uint8_t)Read16(0x0d45 + (uint32_t)slot);
  st->palette = ActorPalette((uint32_t)slot);
  NetLocalRide(st, (uint32_t)slot);
  if ((st->kong == 1 || st->kong == 2) && s_skin[st->kong - 1].owner) {
    const int k = st->kong - 1;
    CopyString(st->skin, sizeof st->skin, s_skin[k].id);
    st->skin_frame = s_skin[k].frame;
    st->skin_dx = s_skin[k].dx;
    st->skin_dy = s_skin[k].dy;
    st->skin_flip = s_skin[k].flip;
  }
}

/* Online game modes: a mod whose header says "-- online: game mode" can be
 * picked on the Online page. The host announces it with this hidden chat
 * line (again to everyone who joins later); each player's game turns that
 * mod on if it has it. The line reaches neither the chat nor the mods. */
static const char kModeLine[] = "#mode:";
static char s_net_game_mode[64]; /* mod id of this session's mode, "" free play */
static void ToggleMod(Mod *m);

static void NetAnnounceMode(void) {
  if (Dkc1NetGetMode() != kDkc1NetHosting) return;
  char line[96];
  snprintf(line, sizeof line, "%s%s", kModeLine, s_net_game_mode);
  Dkc1NetSay(line);
}

/* Turns `want` on (NULL: free play) and every other game mode off. */
static void UseGameMode(Mod *want) {
  for (int i = 0; i < s_mod_count; i++)
    if (s_mods[i].game_mode && s_mods[i].enabled && &s_mods[i] != want) ToggleMod(&s_mods[i]);
  if (want && !want->enabled) ToggleMod(want);
}

/* A mode line from the host: use that mode, or say we do not have it. */
static void NetReceiveMode(const char *id) {
  char note[200];
  if (s_config.bot_number) return; /* an AI player only plays its own mod */
  CopyString(s_net_game_mode, sizeof s_net_game_mode, id);
  Mod *m = id[0] ? FindMod(id) : NULL;
  if (!id[0] || !m || !m->game_mode) {
    UseGameMode(NULL);
    if (id[0]) {
      snprintf(note, sizeof note, "The host plays '%s', which this game does not have", id);
      Dkc1ModsNotify(note);
    }
    return;
  }
  UseGameMode(m);
  snprintf(note, sizeof note, m->enabled ? "Game mode: %s" : "Could not start %s",
           m->name);
  Dkc1ModsNotify(note);
}

typedef struct NetCall { int id; const char *name, *text; } NetCall;
static int PushNetCall(lua_State *L, const void *ctx) {
  const NetCall *c = ctx;
  lua_pushinteger(L, c->id + 1); /* players are numbered 1..16, as in net.players() */
  lua_pushstring(L, c->name);
  if (!c->text) return 2;
  lua_pushstring(L, c->text);
  return 3;
}

static void NetEvents(void) {
  Dkc1NetEvent e;
  char note[160];
  while (Dkc1NetPollEvent(&e)) {
    const NetCall call = {e.player, e.name, e.type == kDkc1NetEventChat ? e.text : NULL};
    switch (e.type) {
    case kDkc1NetEventJoin:
      snprintf(note, sizeof note, "%s joined", e.name);
      Dkc1ModsNotify(note);
      NetAnnounceMode(); /* free play too, so a joiner's own mode stops */
      Fire(kHookNetJoin, PushNetCall, &call);
      break;
    case kDkc1NetEventLeave:
      snprintf(note, sizeof note, "%s left", e.name);
      Dkc1ModsNotify(note);
      Fire(kHookNetLeave, PushNetCall, &call);
      break;
    case kDkc1NetEventChat:
      if (!strncmp(e.text, kModeLine, sizeof kModeLine - 1)) {
        if (e.player == 0 && Dkc1NetGetMode() != kDkc1NetHosting)
          NetReceiveMode(e.text + sizeof kModeLine - 1);
        break;
      }
      snprintf(note, sizeof note, "%s: %s", e.name, e.text);
      Dkc1ModsNotify(note);
      fprintf(stderr, "[net] %s\n", note);
      Fire(kHookNetChat, PushNetCall, &call);
      break;
    case kDkc1NetEventConnected:
      snprintf(note, sizeof note, "Online: joined as player %d", Dkc1NetLocalId() + 1);
      Dkc1ModsNotify(note);
      fprintf(stderr, "[net] %s\n", note);
      break;
    case kDkc1NetEventClosed:
      s_net_game_mode[0] = 0;
      snprintf(note, sizeof note, "Online: %s", e.text);
      Dkc1ModsNotify(note);
      fprintf(stderr, "[net] %s\n", note);
      break;
    }
  }
}

/* Shared world mode (dkc1_coop_world.c): after each game frame, report
 * the local world every 10 frames and apply what the host merged. */
static void SharedWorldService(void) {
  static uint32_t frames;
  static bool was_shared;
  const Dkc1NetMode mode = Dkc1NetGetMode();
  /* AI players stay out of it: what they defeat, collect and finish must not
   * end up in the player's game. */
  if (s_config.bot_number) return;
  const bool shared = Dkc1NetShared() &&
                      (mode == kDkc1NetHosting || mode == kDkc1NetConnected);
  if (shared != was_shared) {
    was_shared = shared;
    Dkc1CoopWorldReset();
  }
  if (!shared) return;
  Dkc1NetWorld local, merged;
  s_game_writes += (uint32_t)Dkc1CoopWorldFrame(s_net_local.in_level, s_net_local.x,
                                                s_net_local.y, &local);
  if (++frames % 10 == 0) Dkc1NetSendWorld(&local);
  if (Dkc1NetTakeWorld(&merged)) {
    /* Counted like mod writes: RetroAchievements waits meanwhile. */
    const int writes = Dkc1CoopWorldApply(&merged, s_net_local.x, s_net_local.y);
    s_game_writes += (uint32_t)writes;
  }
}

static void NetService(bool fresh) {
  if (fresh) NetLocalState(&s_net_local);
  Dkc1NetTick(&s_net_local);
  if (fresh) SharedWorldService();
  NetEvents();
  if (s_config.bots && Dkc1NetGetMode() == kDkc1NetOff && s_config.bots(-1, NULL, 0) > 0)
    s_config.bots(0, NULL, 0); /* we left: they must not stay on a server without us */
}

static bool GhostScreen(const Dkc1NetPlayerState *st, int *sx, int *sy) {
  /* Same place, not the same entrance: coming back from a bonus room or a
   * checkpoint enters the same level through another entrance id. */
  if (!st->in_level || !s_net_local.in_level ||
      Dkc1CoopPlace(st->entrance) != Dkc1CoopPlace(s_net_local.entrance))
    return false;
  /* The same mapping as dkc.world_to_screen. */
  *sx = st->x - Read16(0x088b) + (Dkc1VideoWidth() - 256) / 2;
  *sy = WorldToScreenY(st->y);
  return true;
}

static bool GhostsVisible(void) {
  int sx, sy;
  if (s_self_ghost && s_net_local.in_level) return true;
  for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
    const Dkc1NetPeer *p = Dkc1NetGetPeer(i);
    if (p && i != Dkc1NetLocalId() && p->has_state && GhostScreen(&p->state, &sx, &sy))
      return true;
  }
  return false;
}

static void DrawGhost(const Dkc1NetPlayerState *st, const char *name, uint32_t color, int dx) {
  int sx, sy, x0, y0, x1, y1;
  if (!GhostScreen(st, &sx, &sy)) return;
  sx += dx;
  if (sx < -128 || sx > s_canvas.w + 128 || sy < -128 || sy > s_canvas.h + 160) return;
  enum { kGhostAlpha = 176 };
  const int prop_x = sx + st->prop_dx, prop_y = sy - st->prop_dy; /* world y grows upwards */
  if (st->has_prop && !st->prop_front)
    Dkc1GhostDraw(s_canvas.px, s_canvas.pitch, s_canvas.w, s_canvas.h, prop_x, prop_y,
                  st->prop_pose, st->prop_flip, st->kong, st->prop_palette, kGhostAlpha);
  /* Their skin when we have it, the plain Kong otherwise. */
  int top_y = sy - st->kong_dy;
  bool drawn = false, known = false;
  if (st->skin[0]) {
    drawn = Dkc1GhostSkinDraw(s_canvas.px, s_canvas.pitch, s_canvas.w, s_canvas.h,
                              sx + st->skin_dx, sy + st->skin_dy, st->skin, st->skin_frame,
                              st->skin_flip, st->kong, st->palette, kGhostAlpha);
    if (drawn) {
      top_y = sy + st->skin_dy;
      known = Dkc1GhostSkinBounds(st->skin, st->skin_frame, &x0, &y0, &x1, &y1);
    }
  }
  if (!drawn) {
    Dkc1GhostDraw(s_canvas.px, s_canvas.pitch, s_canvas.w, s_canvas.h, sx + st->kong_dx,
                  top_y, st->pose, st->facing_left, st->kong, st->palette, kGhostAlpha);
    known = Dkc1GhostBounds(st->pose, &x0, &y0, &x1, &y1);
  }
  if (st->has_prop && st->prop_front)
    Dkc1GhostDraw(s_canvas.px, s_canvas.pitch, s_canvas.w, s_canvas.h, prop_x, prop_y,
                  st->prop_pose, st->prop_flip, st->kong, st->prop_palette, kGhostAlpha);
  if (!name || !known) return;
  const int tw = TextWidth(name, 1);
  if (ClassicText()) DrawText(name, sx - tw / 2 + 1, top_y + y0 - 9, 0x80000000u, 1);
  DrawText(name, sx - tw / 2, top_y + y0 - 10, color, 1);
}

static void DrawGhosts(void) {
  if (s_self_ghost) DrawGhost(&s_net_local, "me", 0xffffff, s_self_ghost_dx);
  for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
    const Dkc1NetPeer *p = Dkc1NetGetPeer(i);
    if (p && i != Dkc1NetLocalId() && p->has_state)
      DrawGhost(&p->state, p->name, kGhostColors[i], 0);
  }
}

static void NetStartFromEnvironment(void) {
  const char *name = getenv("DKC1_NET_NAME");
  if (name && *name) CopyString(s_net_name, sizeof s_net_name, name);
  const char *self = getenv("DKC1_NET_SELF_GHOST");
  s_self_ghost = self && atoi(self) != 0;
  s_self_ghost_dx = self ? atoi(self) : 0;
  char error[96] = "";
  const char *host = getenv("DKC1_NET_HOST");
  const char *join = getenv("DKC1_NET_JOIN");
  const char *shared = getenv("DKC1_NET_SHARED");
  if (shared && *shared) Dkc1NetSetShared(atoi(shared) != 0);
  if (host && *host) {
    const int port = atoi(host) > 1 ? atoi(host) : kDkc1NetDefaultPort;
    if (Dkc1NetHost(port, s_net_name, error, sizeof error)) {
      fprintf(stderr, "[net] hosting on UDP port %d\n", port);
      OnlineSetPort(port);
    }
    else
      fprintf(stderr, "[net] cannot host: %s\n", error);
  } else if (join && *join) {
    if (!Dkc1NetJoin(join, s_net_name, error, sizeof error))
      fprintf(stderr, "[net] cannot join: %s\n", error);
  }
}

/* net.host([port]) / net.join(address) -> true | nil, reason */
/* net.bots([count]) -> how many AI players run now | nil, reason. They join
 * the session we are in, ours or somebody else's; offline, it hosts first.
 * At most as many as there are free places. */
static int L_NetBots(lua_State *L) {
  static time_t s_had_some; /* the places of ours that stopped are free only a while later */
  if (lua_isnoneornil(L, 1)) {
    const int now = s_config.bots ? s_config.bots(-1, NULL, 0) : 0;
    if (now) s_had_some = time(NULL);
    lua_pushinteger(L, now);
    return 1;
  }
  lua_Integer count = luaL_checkinteger(L, 1);
  luaL_argcheck(L, count >= 0 && count < kDkc1NetMaxPlayers, 1, "0..15");
  char error[96] = "this build cannot start AI players";
  bool ok = s_config.bots != NULL && !s_config.bot_number;
  if (ok && count > 0)
    for (int i = 0; i < s_mod_count; i++)
      if (s_mods[i].game_mode && s_mods[i].enabled) {
        ok = false;
        snprintf(error, sizeof error, "a game mode is on");
      }
  if (ok && count > 0 && Dkc1NetGetMode() == kDkc1NetOff)
    ok = Dkc1NetHost(kDkc1NetDefaultPort, s_net_name, error, sizeof error);
  char where[64] = "";
  if (ok && count > 0 && !Dkc1NetWhere(where, sizeof where)) {
    ok = false;
    snprintf(error, sizeof error, "not connected yet");
  }
  if (ok && count > 0) { /* only into free places; ours that already play keep theirs */
    int people = 0, ai = 0;
    for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
      const Dkc1NetPeer *p = Dkc1NetGetPeer(i);
      if (!p) continue;
      if (strncmp(p->name, "AI ", 3)) people++;
      else ai++;
    }
    if (ai && !s_config.bots(-1, NULL, 0) && time(NULL) - s_had_some > 15) {
      ok = false;
      snprintf(error, sizeof error, "somebody else added AI players here");
    } else if (count > kDkc1NetMaxPlayers - people) {
      count = kDkc1NetMaxPlayers - people;
    }
  }
  if (!ok) {
    lua_pushnil(L);
    lua_pushstring(L, error);
    return 2;
  }
  lua_pushinteger(L, s_config.bots((int)count, count ? where : NULL, Dkc1NetLocalId() + 1));
  return 1;
}

/* In an AI player only. bot.enter(entrance [, now]): the level played after
 * this one, or right away. */
static int L_BotEnter(lua_State *L) {
  const lua_Integer id = luaL_checkinteger(L, 1);
  const EntranceInfo *e = id >= 0 && id <= 0xffff ? FindEntrance((unsigned)id) : NULL;
  luaL_argcheck(L, e && (!strcmp(e->kind, "main") || !strcmp(e->kind, "checkpoint")), 1,
                "not the main or checkpoint entrance of a level");
  s_config.bot_enter((int)id, lua_toboolean(L, 2));
  return 0;
}

/* bot.play(entrance, run, speed, slips): enter the level and wait there; then
 * play the run (dkc1_bots.c). bot.go(): now. bot.status() -> phase, at, total */
static int L_BotPlay(lua_State *L) {
  const lua_Integer id = luaL_checkinteger(L, 1);
  const EntranceInfo *e = id >= 0 && id <= 0xffff ? FindEntrance((unsigned)id) : NULL;
  luaL_argcheck(L, e && !strcmp(e->kind, "main"), 1, "not the main entrance of a level");
  s_config.bot_play((int)id, luaL_checkstring(L, 2), luaL_optnumber(L, 3, 1), luaL_optnumber(L, 4, 0));
  return 0;
}
static int L_BotGo(lua_State *L) { (void)L; s_config.bot_go(); return 0; }
static int L_BotStatus(lua_State *L) {
  int at, total;
  lua_pushstring(L, s_config.bot_status(&at, &total));
  lua_pushinteger(L, at);
  lua_pushinteger(L, total);
  return 3;
}

static int L_NetHost(lua_State *L) {
  const lua_Integer port = luaL_optinteger(L, 1, kDkc1NetDefaultPort);
  char error[96];
  if (!Dkc1NetHost((int)port, s_net_name, error, sizeof error)) {
    lua_pushnil(L);
    lua_pushstring(L, error);
    return 2;
  }
  lua_pushboolean(L, 1);
  return 1;
}
static int L_NetJoin(lua_State *L) {
  char error[96];
  if (!Dkc1NetJoin(luaL_checkstring(L, 1), s_net_name, error, sizeof error)) {
    lua_pushnil(L);
    lua_pushstring(L, error);
    return 2;
  }
  lua_pushboolean(L, 1);
  return 1;
}
static int L_NetLeave(lua_State *L) { (void)L; Dkc1NetLeave(); return 0; }
static int L_NetSay(lua_State *L) {
  const char *text = luaL_checkstring(L, 1);
  const bool ok = Dkc1NetSay(text);
  if (ok) {
    char note[160];
    snprintf(note, sizeof note, "%s: %s", s_net_name, text);
    Dkc1ModsNotify(note);
  }
  lua_pushboolean(L, ok);
  return 1;
}
static int L_NetStatus(lua_State *L) {
  static const char *const kNames[] = {"off", "hosting", "connecting", "connected"};
  lua_pushstring(L, kNames[Dkc1NetGetMode()]);
  return 1;
}
static int L_NetId(lua_State *L) {
  const int id = Dkc1NetLocalId();
  if (id < 0) lua_pushnil(L);
  else lua_pushinteger(L, id + 1);
  return 1;
}
static int L_NetName(lua_State *L) { lua_pushstring(L, s_net_name); return 1; }
static int L_NetSetName(lua_State *L) {
  const char *name = luaL_checkstring(L, 1);
  char clean[kDkc1NetNameMax + 1];
  size_t n = 0;
  for (; *name && n < kDkc1NetNameMax; name++)
    if ((unsigned char)*name >= 32 && (unsigned char)*name < 127) clean[n++] = *name;
  clean[n] = 0;
  luaL_argcheck(L, n > 0, 1, "empty name");
  CopyString(s_net_name, sizeof s_net_name, clean);
  return 0;
}
/* net.skin(kong, id, frame, x, y, flip): that Kong (1 Donkey, 2 Diddy) is
 * drawn as picture `frame` of skin `id`, standing at x, y in the game's
 * 256-pixel view. Other players see it on our ghost. net.skin(kong) ends it. */
static int L_NetSkin(lua_State *L) {
  const lua_Integer kong = luaL_checkinteger(L, 1);
  luaL_argcheck(L, kong == 1 || kong == 2, 1, "1 (Donkey) or 2 (Diddy)");
  Mod *m = ModOf(L);
  if (lua_isnoneornil(L, 2)) {
    if (s_skin[kong - 1].owner == m) memset(&s_skin[kong - 1], 0, sizeof s_skin[0]);
    return 0;
  }
  size_t len;
  const char *id = luaL_checklstring(L, 2, &len);
  luaL_argcheck(L, len > 0 && len <= kDkc1NetSkinMax, 2, "1 to 23 characters");
  for (size_t i = 0; i < len; i++)
    luaL_argcheck(L, isalnum((unsigned char)id[i]) || id[i] == '_' || id[i] == '-', 2,
                  "letters, digits, _ and - only");
  const lua_Integer frame = luaL_checkinteger(L, 3);
  const lua_Integer x = luaL_checkinteger(L, 4), y = luaL_checkinteger(L, 5);
  CopyString(s_skin[kong - 1].id, sizeof s_skin[0].id, id);
  s_skin[kong - 1].owner = m;
  s_skin[kong - 1].frame = (uint16_t)frame;
  s_skin[kong - 1].flip = (uint8_t)lua_toboolean(L, 6);
  /* Only the Kong we control is sent: measure from where he is this frame. */
  if (s_net_local.in_level && s_net_local.kong == kong) {
    s_skin[kong - 1].dx = (int16_t)(x - (int16_t)(s_net_local.x - Read16(0x088b)));
    s_skin[kong - 1].dy = (int16_t)(y - WorldToScreenY(s_net_local.y));
  }
  return 0;
}
/* net.screens(on): show the other players' screens (and send ours). */
static int L_NetScreens(lua_State *L) {
  const Mod *m = ModOf(L);
  const bool on = lua_toboolean(L, 1);
  if (on) s_screens_owner = m;
  else if (s_screens_owner == m) s_screens_owner = NULL;
  Dkc1ScreensSetViewing(s_screens_owner != NULL);
  return 0;
}
static int CheckPlayerId(lua_State *L) {
  const lua_Integer id = luaL_checkinteger(L, 1);
  luaL_argcheck(L, id >= 1 && id <= kDkc1NetMaxPlayers, 1, "player 1..16");
  return (int)id - 1;
}
/* net.screen(id) -> {age, lives, in_level} or nil */
static int L_NetScreen(lua_State *L) {
  Dkc1ScreenInfo info;
  if (!Dkc1ScreensInfo(CheckPlayerId(L), &info)) { lua_pushnil(L); return 1; }
  lua_newtable(L);
  lua_pushinteger(L, info.age); lua_setfield(L, -2, "age");
  lua_pushinteger(L, info.lives); lua_setfield(L, -2, "lives");
  lua_pushboolean(L, info.in_level); lua_setfield(L, -2, "in_level");
  return 1;
}
/* hud.player_screen(id, x, y, w, h [, light]): that player's screen, scaled
 * to w x h; light 0-255 dims it. False when there is none yet. */
static int L_PlayerScreen(lua_State *L) {
  RequireCanvas(L);
  const int id = CheckPlayerId(L);
  const int x = (int)luaL_checkinteger(L, 2), y = (int)luaL_checkinteger(L, 3);
  const int w = (int)luaL_checkinteger(L, 4), h = (int)luaL_checkinteger(L, 5);
  lua_Integer light = luaL_optinteger(L, 6, 255);
  if (light < 0) light = 0;
  if (light > 255) light = 255;
  luaL_argcheck(L, w >= 1 && w <= 1024 && h >= 1 && h <= 1024, 4, "size 1..1024");
  const Dkc1NetPeer *peer = Dkc1NetGetPeer(id);
  const bool me = Dkc1NetGetMode() == kDkc1NetOff || id == Dkc1NetLocalId();
  const uint32_t *px = Dkc1ScreensPicture(id, me ? &s_net_local
      : peer && peer->has_state ? &peer->state : NULL);
  lua_pushboolean(L, px != NULL);
  if (!px) return 1;
  /* Bilinear, in 1/256 texels. */
  for (int j = 0; j < h; j++) {
    const int py = y + j;
    if (py < 0 || py >= s_canvas.h) continue;
    int v = (int)(((int64_t)(2 * j + 1) * kDkc1ScreenHeight * 128) / h) - 128;
    if (v < 0) v = 0;
    const int v0 = v >> 8, v1 = v0 + 1 < kDkc1ScreenHeight ? v0 + 1 : v0, fv = v & 255;
    uint32_t *row = (uint32_t *)(s_canvas.px + (size_t)py * s_canvas.pitch);
    for (int i = 0; i < w; i++) {
      const int at = x + i;
      if (at < 0 || at >= s_canvas.w) continue;
      int u = (int)(((int64_t)(2 * i + 1) * kDkc1ScreenWidth * 128) / w) - 128;
      if (u < 0) u = 0;
      const int u0 = u >> 8, u1 = u0 + 1 < kDkc1ScreenWidth ? u0 + 1 : u0, fu = u & 255;
      const uint32_t a = px[v0 * kDkc1ScreenWidth + u0], b = px[v0 * kDkc1ScreenWidth + u1];
      const uint32_t c = px[v1 * kDkc1ScreenWidth + u0], d = px[v1 * kDkc1ScreenWidth + u1];
      uint32_t out = 0xff000000u;
      for (int sh = 0; sh <= 16; sh += 8) {
        const int top = (int)((a >> sh) & 255) * (256 - fu) + (int)((b >> sh) & 255) * fu;
        const int low = (int)((c >> sh) & 255) * (256 - fu) + (int)((d >> sh) & 255) * fu;
        const int mix = (top * (256 - fv) + low * fv) >> 16;
        out |= (uint32_t)(mix * (int)light / 255) << sh;
      }
      row[at] = out;
    }
  }
  return 1;
}

/* net.mode(): the id of this session's game mode mod, nil in free play or
 * offline. */
static int L_NetMode(lua_State *L) {
  if (Dkc1NetGetMode() == kDkc1NetOff || !s_net_game_mode[0]) lua_pushnil(L);
  else lua_pushstring(L, s_net_game_mode);
  return 1;
}
static int L_NetPlayers(lua_State *L) {
  lua_newtable(L);
  int n = 0;
  for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
    const Dkc1NetPeer *p = Dkc1NetGetPeer(i);
    if (!p) continue;
    const bool me = i == Dkc1NetLocalId();
    const Dkc1NetPlayerState *st = me ? &s_net_local : &p->state;
    lua_newtable(L);
    lua_pushinteger(L, i + 1); lua_setfield(L, -2, "id");
    lua_pushstring(L, p->name); lua_setfield(L, -2, "name");
    lua_pushboolean(L, me); lua_setfield(L, -2, "me");
    const bool known = me || p->has_state;
    lua_pushboolean(L, known && st->in_level); lua_setfield(L, -2, "in_level");
    if (known && st->in_level) {
      if (st->skin[0]) { lua_pushstring(L, st->skin); lua_setfield(L, -2, "skin"); }
      lua_pushinteger(L, LevelOf(st->entrance)); lua_setfield(L, -2, "level");
      lua_pushinteger(L, st->entrance); lua_setfield(L, -2, "area");
      lua_pushinteger(L, st->x); lua_setfield(L, -2, "x");
      lua_pushinteger(L, st->y); lua_setfield(L, -2, "y");
      lua_pushinteger(L, st->kong); lua_setfield(L, -2, "kong");
    }
    lua_rawseti(L, -2, ++n);
  }
  return 1;
}

static void RegisterApi(lua_State *L) {
  static const luaL_Reg kLibs[] = {
    {LUA_GNAME, luaopen_base},       {LUA_TABLIBNAME, luaopen_table},
    {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
    {LUA_UTF8LIBNAME, luaopen_utf8}, {LUA_COLIBNAME, luaopen_coroutine},
    {LUA_OSLIBNAME, luaopen_os},     {NULL, NULL}};
  for (const luaL_Reg *lib = kLibs; lib->func; lib++) {
    luaL_requiref(L, lib->name, lib->func, 1);
    lua_pop(L, 1);
  }
  /* Sandbox: no file or process access, no bytecode. */
  static const char *const kRemovedGlobals[] = {"dofile", "loadfile", NULL};
  for (const char *const *g = kRemovedGlobals; *g; g++) {
    lua_pushnil(L);
    lua_setglobal(L, *g);
  }
  lua_getglobal(L, "os");
  static const char *const kRemovedOs[] = {"execute", "exit", "getenv", "remove",
                                           "rename", "tmpname", "setlocale", NULL};
  for (const char *const *f = kRemovedOs; *f; f++) {
    lua_pushnil(L);
    lua_setfield(L, -2, *f);
  }
  lua_pop(L, 1);
  lua_getglobal(L, "string");
  lua_pushnil(L);
  lua_setfield(L, -2, "dump");
  lua_pop(L, 1);
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "dkc1_loaded");

  static const luaL_Reg kGlobals[] = {
    {"hook_event", L_HookEvent},
    {"print", L_Print},
    {"log", L_Print},
    {"notify", L_Notify},
    {"require", L_Require},
    {"load", L_Load},
    {"mod_storage_save", L_StorageSave},
    {"mod_storage_load", L_StorageLoad},
    {"mod_storage_load_number", L_StorageLoadNumber},
    {"mod_storage_load_bool", L_StorageLoadBool},
    {"mod_storage_remove", L_StorageRemove},
    {"hook_mod_menu_checkbox", L_MenuCheckbox},
    {"hook_mod_menu_slider", L_MenuSlider},
    {"hook_mod_menu_button", L_MenuButton},
    {NULL, NULL}};
  SetFuncs(L, NULL, kGlobals);

  static const luaL_Reg kMemory[] = {
    {"read_u8", L_ReadU8},   {"read_s8", L_ReadS8},   {"read_u16", L_ReadU16},
    {"read_s16", L_ReadS16}, {"read_u24", L_ReadU24}, {"write_u8", L_WriteU8},
    {"write_u16", L_WriteU16}, {"read_bytes", L_ReadBytes},
    {"write_bytes", L_WriteBytes}, {NULL, NULL}};
  SetFuncs(L, "memory", kMemory);
  static const luaL_Reg kRom[] = {
    {"read_u8", L_RomU8}, {"read_u16", L_RomU16}, {"size", L_RomSize}, {NULL, NULL}};
  SetFuncs(L, "rom", kRom);
  static const luaL_Reg kPpu[] = {
    {"get_color", L_GetColor}, {"set_color", L_SetColor},
    {"read_vram", L_ReadVram}, {"scroll", L_Scroll}, {"write_vram", L_WriteVram}, {NULL, NULL}};
  SetFuncs(L, "ppu", kPpu);
  static const luaL_Reg kInput[] = {
    {"held", L_Held}, {"pressed", L_Pressed}, {NULL, NULL}};
  SetFuncs(L, "input", kInput);
  static const luaL_Reg kHud[] = {
    {"width", L_HudWidth}, {"height", L_HudHeight}, {"rgba", L_Rgba},
    {"rect", L_Rect}, {"rect_outline", L_RectOutline}, {"pixel", L_Pixel},
    {"text", L_Text}, {"measure", L_Measure}, {"font", L_Font}, {"load_image", L_LoadImage},
    {"image", L_Image}, {"image_size", L_ImageSize}, {NULL, NULL}};
  SetFuncs(L, "hud", kHud);
  static const luaL_Reg kDkc[] = {
    {"frame", L_Frame},       {"bananas", L_Bananas},
    {"set_bananas", L_SetBananas}, {"lives", L_Lives},
    {"set_lives", L_SetLives}, {"kong", L_Kong},
    {"kong_letters", L_Letters}, {"set_kong_letters", L_SetLetters},
    {"camera", L_Camera},     {"level", L_Level},
    {"area", L_Area},         {"level_frames", L_LevelFrames},
    {"entrance_info", L_EntranceInfo}, {"level_name", L_LevelName},
    {"levels", L_Levels},     {"level_start", L_LevelStart},
    {"sprite_name", L_SpriteName}, {"riding", L_Riding},
    {"spawn", L_Spawn},       {"warp_next", L_WarpNext},       {"spawnable", L_Spawnable},
    {"animal_tokens", L_AnimalTokens},
    {"in_level", L_InLevel},  {"game_mode", L_GameMode},
    {"actor", L_Actor},       {"actors", L_Actors},
    {"player", L_Player},     {"set_actor", L_SetActor},
    {"world_to_screen", L_WorldToScreen},
    {"view_shift", L_ViewShift}, {NULL, NULL}};
  SetFuncs(L, "dkc", kDkc);
  static const luaL_Reg kNet[] = {
    {"host", L_NetHost},     {"join", L_NetJoin},       {"leave", L_NetLeave},
    {"say", L_NetSay},       {"status", L_NetStatus},   {"id", L_NetId},
    {"name", L_NetName},     {"set_name", L_NetSetName}, {"players", L_NetPlayers},
    {"skin", L_NetSkin},     {"screens", L_NetScreens},  {"screen", L_NetScreen},
    {"bots", L_NetBots},     {"mode", L_NetMode},
    {NULL, NULL}};
  SetFuncs(L, "net", kNet);
  if (s_config.bot_number) {
    static const luaL_Reg kBot[] = {
        {"enter", L_BotEnter}, {"play", L_BotPlay}, {"go", L_BotGo}, {"status", L_BotStatus}, {NULL, NULL}};
    SetFuncs(L, "bot", kBot);
    lua_getglobal(L, "bot");
    lua_pushinteger(L, s_config.bot_number);
    lua_setfield(L, -2, "number");
    lua_pushinteger(L, s_config.bot_owner);
    lua_setfield(L, -2, "owner");
    lua_pop(L, 1);
  }

  lua_getglobal(L, "dkc");
  lua_newtable(L);
  for (size_t i = 0; i < sizeof kDkc1ModWramNames / sizeof *kDkc1ModWramNames; i++) {
    lua_pushinteger(L, kDkc1ModWramNames[i].offset);
    lua_setfield(L, -2, kDkc1ModWramNames[i].name);
  }
  lua_setfield(L, -2, "wram");
  lua_newtable(L);
  for (size_t i = 0; i < sizeof kDkc1ModActorFields / sizeof *kDkc1ModActorFields; i++) {
    lua_pushinteger(L, kDkc1ModActorFields[i].base);
    lua_setfield(L, -2, kDkc1ModActorFields[i].name);
  }
  lua_setfield(L, -2, "actor_fields");
  lua_pop(L, 1);

  for (int h = 0; h < kHookCount; h++) {
    lua_pushinteger(L, h);
    lua_setglobal(L, kHookNames[h]);
  }
  static const struct { const char *name; int bit; } kButtons[] = {
    {"BUTTON_B", 0},     {"BUTTON_Y", 1},     {"BUTTON_SELECT", 2},
    {"BUTTON_START", 3}, {"BUTTON_UP", 4},    {"BUTTON_DOWN", 5},
    {"BUTTON_LEFT", 6},  {"BUTTON_RIGHT", 7}, {"BUTTON_A", 8},
    {"BUTTON_X", 9},     {"BUTTON_L", 10},    {"BUTTON_R", 11}};
  for (size_t i = 0; i < sizeof kButtons / sizeof *kButtons; i++) {
    lua_pushinteger(L, 1 << kButtons[i].bit);
    lua_setglobal(L, kButtons[i].name);
  }
  static const struct { const char *name; int value; } kKongs[] = {
    {"KONG_DONKEY", 1}, {"KONG_DIDDY", 2},
    {"ANIMAL_RAMBI", 0x09}, {"ANIMAL_EXPRESSO", 0x0a}, {"ANIMAL_WINKY", 0x0b},
    {"ANIMAL_ENGUARDE", 0x0c}, {"ANIMAL_SQUAWKS", 0x0d},
    {"LEVEL_EXIT_COMPLETE", kLevelExitComplete},
    {"LEVEL_EXIT_DEATH", kLevelExitDeath},
    {"LEVEL_EXIT_QUIT", kLevelExitQuit}};
  for (size_t i = 0; i < sizeof kKongs / sizeof *kKongs; i++) {
    lua_pushinteger(L, kKongs[i].value);
    lua_setglobal(L, kKongs[i].name);
  }

  Mod *m = ModOf(L);
  lua_pushstring(L, m->id);
  lua_setglobal(L, "MOD_ID");
  lua_pushstring(L, m->name);
  lua_setglobal(L, "MOD_NAME");
  lua_pushstring(L, "1.2");
  lua_setglobal(L, "DKC_MOD_API_VERSION");
  RegisterExtraApi(L);
}

/* ------------------------------------------------------------------------ */
/* Mods menu                                                                 */

enum { kPageMain, kPageMods, kPageOptions, kPageRa, kPageOnline,
       kPageSettings, kPageSettingList, kPageCount };

static struct {
  bool open;
  bool launcher; /* the start menu: nothing has run yet */
  int page;
  int cursor[kPageCount];
  int mod;      /* index whose options are shown */
  int category; /* kDkc1Setting* shown on kPageSettingList */
  int capture;  /* host setting waiting for a key or button, or -1 */
  int capture_frames;
  int first;    /* first row drawn on kPageSettingList */
  bool reset_armed; /* Reset Game chosen once: the next A confirms */
  unsigned tick; /* menu redraws, for the pointer animation */
} s_menu = {.capture = -1};

/* Main page entries; RetroAchievements only in builds that have it. The
 * start menu offers Play and Quit, the in-game menu Continue and the mod
 * folder tools. */
enum { kMainContinue, kMainOptions, kMainMods, kMainOnline, kMainRa,
       kMainReset, kMainReload, kMainFolder, kMainQuit, kMainCount };

static int MainItems(int *ids) {
  int n = 0;
  ids[n++] = kMainContinue;
  if (s_menu.launcher) {
    if (s_config.settings) ids[n++] = kMainOptions;
    ids[n++] = kMainOnline;
    ids[n++] = kMainMods;
  } else {
    if (s_config.settings) ids[n++] = kMainOptions;
    ids[n++] = kMainMods;
    ids[n++] = kMainOnline;
  }
#ifdef DKC1_HAVE_RCHEEVOS
  ids[n++] = kMainRa;
#endif
  if (s_menu.launcher) {
    if (s_config.quit) ids[n++] = kMainQuit;
    return n;
  }
  if (s_config.reset_game) ids[n++] = kMainReset;
  ids[n++] = kMainReload;
  if (s_config.open_folder) ids[n++] = kMainFolder;
  return n;
}

/* Host settings of one category, as indexes into s_config.settings. */
static int SettingRows(int category, int *rows, int max) {
  const Dkc1HostSettings *hs = s_config.settings;
  int n = 0;
  for (int i = 0; hs && i < hs->count && n < max; i++)
    if (hs->items[i].category == category) rows[n++] = i;
  return n;
}

static void SettingAdjust(int index, int direction) {
  const Dkc1HostSettings *hs = s_config.settings;
  const Dkc1HostSetting *it = &hs->items[index];
  int v = hs->get(index);
  if (it->kind == kDkc1SettingChoice) {
    int count = 1;
    for (const char *c = it->choices; c && *c; c++) count += *c == '|';
    v = (v + direction + count) % count;
  } else if (it->kind == kDkc1SettingRange) {
    v += direction * (it->step > 0 ? it->step : 1);
    if (v < it->min) v = it->min;
    if (v > it->max) v = it->max;
  } else {
    return;
  }
  hs->set(index, v);
}

static void SettingsInput(int action, int *cur) {
  if (action == kDkc1ModMenuErase) action = kDkc1ModMenuBack;
  if (s_menu.page == kPageSettings) {
    if (action == kDkc1ModMenuBack) s_menu.page = kPageMain;
    if (action == kDkc1ModMenuUp) *cur = (*cur + kDkc1SettingCategoryCount - 1) % kDkc1SettingCategoryCount;
    if (action == kDkc1ModMenuDown) *cur = (*cur + 1) % kDkc1SettingCategoryCount;
    if (action == kDkc1ModMenuAccept || action == kDkc1ModMenuRight) {
      s_menu.category = *cur;
      s_menu.page = kPageSettingList;
      s_menu.cursor[kPageSettingList] = 0;
      s_menu.first = 0;
    }
    return;
  }
  int rows[64];
  const int count = SettingRows(s_menu.category, rows, 64);
  if (action == kDkc1ModMenuBack) {
    s_menu.page = kPageSettings;
    return;
  }
  if (!count) return;
  if (action == kDkc1ModMenuUp) *cur = (*cur + count - 1) % count;
  if (action == kDkc1ModMenuDown) *cur = (*cur + 1) % count;
  if (*cur >= count) *cur = count - 1;
  const int index = rows[*cur];
  const int kind = s_config.settings->items[index].kind;
  if (action == kDkc1ModMenuLeft) SettingAdjust(index, -1);
  if (action == kDkc1ModMenuRight) SettingAdjust(index, 1);
  if (action == kDkc1ModMenuAccept) {
    if (kind == kDkc1SettingKey || kind == kDkc1SettingButton) {
      s_menu.capture = index;
      s_menu.capture_frames = 0;
    } else if (kind == kDkc1SettingAction) {
      s_config.settings->set(index, 1);
    } else {
      SettingAdjust(index, 1);
    }
  }
}

bool Dkc1ModMenuIsCapturing(void) { return s_menu.open && s_menu.capture >= 0; }

bool Dkc1ModMenuCaptureWantsKey(void) {
  return Dkc1ModMenuIsCapturing() &&
         s_config.settings->items[s_menu.capture].kind == kDkc1SettingKey;
}

void Dkc1ModMenuCapture(int code) {
  if (!Dkc1ModMenuIsCapturing()) return;
  if (code > 0) s_config.settings->set(s_menu.capture, code);
  s_menu.capture = -1;
}

void Dkc1ModMenuOpenLauncher(void) {
  if (!s_initialized) return;
  s_menu.open = true;
  s_menu.launcher = true;
  s_menu.page = kPageMain;
  s_menu.cursor[kPageMain] = 0;
}

bool Dkc1ModMenuIsLauncher(void) { return s_menu.open && s_menu.launcher; }

static bool s_launcher_live;
void Dkc1ModMenuSetLauncherLive(bool live) { s_launcher_live = live; }

#ifdef DKC1_HAVE_RCHEEVOS
/* RetroAchievements page: a login form while logged out, otherwise the
 * progress summary and the achievement list. */
enum { kRaMaxRows = 320 };
static struct {
  int field; /* -1 none, 0 user name, 1 password */
  char user[64];
  char password[128];
  char message[96];
  Dkc1RaRow rows[kRaMaxRows];
  int row_count;
  int first; /* first item drawn */
  bool was_logged_in;
} s_ra = {.field = -1};

static void RaWipePassword(void) {
  volatile char *p = s_ra.password;
  for (size_t i = 0; i < sizeof s_ra.password; i++) p[i] = 0;
}

static void RaRefresh(void) {
  s_ra.row_count = Dkc1AchievementsList(s_ra.rows, kRaMaxRows);
}

static void RaOpen(void) {
  s_menu.page = kPageRa;
  s_menu.cursor[kPageRa] = 0;
  s_ra.field = -1;
  s_ra.first = 0;
  s_ra.message[0] = 0;
  Dkc1RaStatus status;
  Dkc1AchievementsGetStatus(&status);
  s_ra.was_logged_in = status.login == kDkc1RaLoggedIn;
  RaRefresh();
}

static void RaLogin(void) {
  s_ra.field = -1;
  if (!s_ra.user[0] || !s_ra.password[0]) {
    snprintf(s_ra.message, sizeof s_ra.message,
             "Type your user name and password first");
    return;
  }
  s_ra.message[0] = 0;
  Dkc1AchievementsLogin(s_ra.user, s_ra.password);
  RaWipePassword();
}

static void RaInput(int action, int *cur) {
  Dkc1RaStatus status;
  Dkc1AchievementsGetStatus(&status);
  if (s_ra.field >= 0) {
    char *text = s_ra.field == 0 ? s_ra.user : s_ra.password;
    if (action == kDkc1ModMenuErase) {
      size_t n = strlen(text);
      while (n > 0 && (text[n - 1] & 0xc0) == 0x80) n--;
      if (n > 0) n--;
      text[n] = 0;
    } else if (action == kDkc1ModMenuAccept) {
      if (s_ra.field == 0) { s_ra.field = 1; *cur = 1; }
      else RaLogin();
    } else if (action == kDkc1ModMenuBack) {
      s_ra.field = -1;
    } else if (action == kDkc1ModMenuUp || action == kDkc1ModMenuDown) {
      s_ra.field = -1;
      *cur = action == kDkc1ModMenuUp ? (*cur + 2) % 3 : (*cur + 1) % 3;
    }
    return;
  }
  if (action == kDkc1ModMenuBack) {
    RaWipePassword();
    s_menu.page = kPageMain;
    return;
  }
  if (status.login != kDkc1RaLoggedIn) {
    if (status.login == kDkc1RaLoggingIn) return;
    if (action == kDkc1ModMenuUp) *cur = (*cur + 2) % 3;
    if (action == kDkc1ModMenuDown) *cur = (*cur + 1) % 3;
    if (action == kDkc1ModMenuAccept) {
      if (*cur < 2) s_ra.field = *cur;
      else RaLogin();
    }
    return;
  }
  RaRefresh();
  const int count = 1 + s_ra.row_count;
  if (action == kDkc1ModMenuUp) *cur = (*cur + count - 1) % count;
  if (action == kDkc1ModMenuDown) *cur = (*cur + 1) % count;
  if (action == kDkc1ModMenuLeft) *cur = *cur > 5 ? *cur - 5 : 0;
  if (action == kDkc1ModMenuRight) *cur = *cur + 5 < count ? *cur + 5 : count - 1;
  if (action == kDkc1ModMenuAccept && *cur == 0) {
    Dkc1AchievementsLogout();
    s_ra.row_count = 0;
    *cur = 0;
  }
}
#endif

/* Online page ------------------------------------------------------------- */

enum { kOnlineName, kOnlineAddress, kOnlinePort, kOnlineMode, kOnlineShared,
       kOnlineHost, kOnlineJoin, kOnlineOffItems };
enum { kOnlineSharedOn, kOnlineChat, kOnlineLeave, kOnlineOnItems };
struct OnlineState {
  int field; /* item being typed into, -1 none */
  char name[kDkc1NetNameMax + 1];
  char address[128];
  char port[8];
  char chat[kDkc1NetChatMax + 1];
  char message[96];
  char mode[64]; /* game mode to host with: a mod id, "" free play */
  bool loaded;
};
static struct OnlineState s_online = {.field = -1};

static void OnlineSave(void);

/* The game-mode mods, in list order; the mode chosen for hosting when it
 * is one of them, else NULL (free play). */
static Mod *OnlineModeMod(void) {
  Mod *m = s_online.mode[0] ? FindMod(s_online.mode) : NULL;
  return m && m->game_mode ? m : NULL;
}
static void OnlineStepMode(int step) {
  const Mod *now = OnlineModeMod();
  int at = -1, count = 0, ids[kMaxMods];
  for (int i = 0; i < s_mod_count; i++) {
    if (!s_mods[i].game_mode) continue;
    if (&s_mods[i] == now) at = count;
    ids[count++] = i;
  }
  /* Positions: -1 free play, then each mode. */
  int next = at + step;
  if (next < -1) next = count - 1;
  if (next >= count) next = -1;
  if (next < 0) s_online.mode[0] = 0;
  else CopyString(s_online.mode, sizeof s_online.mode, s_mods[ids[next]].id);
  OnlineSave();
  /* Offline it starts now; online it waits for the next game. */
  if (Dkc1NetGetMode() == kDkc1NetOff) UseGameMode(OnlineModeMod());
}

static const char *SavedGameMode(void) { return s_online.mode; }

static void OnlineSetPort(int port) {
  snprintf(s_online.port, sizeof s_online.port, "%d", port);
}

static void OnlineConfigPath(char *out, size_t size) {
  snprintf(out, size, "%s/online.cfg", s_user_dir);
}

static void OnlineSave(void) {
  if (!s_user_dir[0]) return;
  char path[1100];
  OnlineConfigPath(path, sizeof path);
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "name=%s\naddress=%s\nport=%s\nshared=%d\nmode=%s\n", s_net_name,
          s_online.address, s_online.port, Dkc1NetShared() ? 1 : 0, s_online.mode);
  fclose(f);
}

static void OnlineLoad(void) {
  if (s_online.loaded) return;
  s_online.loaded = true;
  snprintf(s_online.port, sizeof s_online.port, "%d", kDkc1NetDefaultPort);
  if (!s_user_dir[0]) return;
  char path[1100], line[256];
  OnlineConfigPath(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq++ = 0;
    if (!strcmp(line, "name") && *eq) CopyString(s_net_name, sizeof s_net_name, eq);
    else if (!strcmp(line, "address")) CopyString(s_online.address, sizeof s_online.address, eq);
    else if (!strcmp(line, "port") && *eq) CopyString(s_online.port, sizeof s_online.port, eq);
    else if (!strcmp(line, "mode")) CopyString(s_online.mode, sizeof s_online.mode, eq);
    else if (!strcmp(line, "shared")) Dkc1NetSetShared(atoi(eq) != 0);
  }
  fclose(f);
}

static void OnlineOpen(void) {
  OnlineLoad();
  s_menu.page = kPageOnline;
  s_menu.cursor[kPageOnline] = 0;
  s_online.field = -1;
  s_online.message[0] = 0;
  CopyString(s_online.name, sizeof s_online.name, s_net_name);
}

static bool OnlineActive(void) { return Dkc1NetGetMode() != kDkc1NetOff; }

static char *OnlineFieldText(int field, size_t *size) {
  if (OnlineActive()) {
    *size = sizeof s_online.chat;
    return field == kOnlineChat ? s_online.chat : NULL;
  }
  switch (field) {
  case kOnlineName: *size = sizeof s_online.name; return s_online.name;
  case kOnlineAddress: *size = sizeof s_online.address; return s_online.address;
  case kOnlinePort: *size = sizeof s_online.port; return s_online.port;
  default: return NULL;
  }
}

static void OnlineText(const char *utf8) {
  size_t size = 0;
  char *text = OnlineFieldText(s_online.field, &size);
  if (!text || !utf8) return;
  for (const char *c = utf8; *c; c++) {
    const unsigned char ch = (unsigned char)*c;
    if (ch < 32 || ch >= 127) continue; /* names and chat are ASCII */
    if (s_online.field == kOnlinePort && (ch < '0' || ch > '9')) continue;
    if (s_online.field == kOnlineAddress && ch == ' ') continue;
    const size_t n = strlen(text);
    if (n + 1 < size) { text[n] = (char)ch; text[n + 1] = 0; }
  }
}

/* Applies a finished field. */
static void OnlineCommit(int field) {
  if (field == kOnlineName && s_online.name[0]) {
    CopyString(s_net_name, sizeof s_net_name, s_online.name);
    OnlineSave();
  } else if (field == kOnlineAddress || field == kOnlinePort) {
    OnlineSave();
  } else if (field == kOnlineChat && s_online.chat[0]) {
    if (Dkc1NetSay(s_online.chat)) {
      char note[160];
      snprintf(note, sizeof note, "%s: %s", s_net_name, s_online.chat);
      Dkc1ModsNotify(note);
    }
    s_online.chat[0] = 0;
  }
}

static void OnlineInput(int action, int *cur) {
  const bool active = OnlineActive();
  const int count = active ? kOnlineOnItems : kOnlineOffItems;
  if (s_online.field >= 0) {
    size_t size = 0;
    char *text = OnlineFieldText(s_online.field, &size);
    if (action == kDkc1ModMenuErase && text) {
      const size_t n = strlen(text);
      if (n) text[n - 1] = 0;
    } else if (action == kDkc1ModMenuAccept) {
      OnlineCommit(s_online.field);
      s_online.field = -1;
    } else if (action == kDkc1ModMenuBack) {
      if (s_online.field == kOnlineName) CopyString(s_online.name, sizeof s_online.name, s_net_name);
      s_online.field = -1;
    } else if (action == kDkc1ModMenuUp || action == kDkc1ModMenuDown) {
      OnlineCommit(s_online.field);
      s_online.field = -1;
      *cur = (*cur + (action == kDkc1ModMenuUp ? count - 1 : 1)) % count;
    }
    return;
  }
  if (action == kDkc1ModMenuBack || action == kDkc1ModMenuErase) {
    s_menu.page = kPageMain;
    return;
  }
  if (*cur >= count) *cur = 0;
  if (action == kDkc1ModMenuUp) *cur = (*cur + count - 1) % count;
  if (action == kDkc1ModMenuDown) *cur = (*cur + 1) % count;
  if (!active && *cur == kOnlineMode &&
      (action == kDkc1ModMenuLeft || action == kDkc1ModMenuRight ||
       action == kDkc1ModMenuAccept)) {
    OnlineStepMode(action == kDkc1ModMenuLeft ? -1 : 1);
    return;
  }
  if (action != kDkc1ModMenuAccept) return;
  char error[96] = "";
  s_online.message[0] = 0;
  if (active) {
    if (*cur == kOnlineSharedOn) {
      if (Dkc1NetGetMode() == kDkc1NetHosting) {
        Dkc1NetSetShared(!Dkc1NetShared());
        OnlineSave();
      } else {
        snprintf(s_online.message, sizeof s_online.message, "Only the host can change this");
      }
    } else if (*cur == kOnlineChat) {
      s_online.field = kOnlineChat;
    } else if (*cur == kOnlineLeave) {
      Dkc1NetLeave();
      s_net_game_mode[0] = 0;
      UseGameMode(OnlineModeMod()); /* back to this player's own choice */
      Dkc1ModsNotify("Left the online game");
      *cur = 0;
    }
    return;
  }
  if (*cur <= kOnlinePort) {
    s_online.field = *cur;
  } else if (*cur == kOnlineShared) {
    Dkc1NetSetShared(!Dkc1NetShared());
    OnlineSave();
  } else if (*cur == kOnlineHost) {
    const int port = atoi(s_online.port);
    Mod *game = OnlineModeMod();
    /* A game mode runs its own rules: no shared world under it. */
    if (game && Dkc1NetShared()) Dkc1NetSetShared(false);
    if (Dkc1NetHost(port, s_net_name, error, sizeof error)) {
      char note[160];
      CopyString(s_net_game_mode, sizeof s_net_game_mode, game ? game->id : "");
      UseGameMode(game);
      snprintf(note, sizeof note, "Hosting on UDP port %d%s%s", port,
               Dkc1NetShared() ? ", shared world" : "",
               game ? (game->enabled ? ", game mode" : ", game mode could not start") : "");
      Dkc1ModsNotify(note);
      fprintf(stderr, "[net] %s\n", note);
      *cur = 0;
    } else {
      snprintf(s_online.message, sizeof s_online.message, "Cannot host: %s", error);
    }
  } else if (*cur == kOnlineJoin) {
    s_net_game_mode[0] = 0; /* the host says which */
    /* No address typed: the chosen game mode's own server, if it names one. */
    const Mod *game = OnlineModeMod();
    const char *address = s_online.address[0] ? s_online.address
                          : game && game->server[0] ? game->server : "";
    if (!address[0]) {
      snprintf(s_online.message, sizeof s_online.message, "Type the host's address first");
    } else if (Dkc1NetJoin(address, s_net_name, error, sizeof error)) {
      if (!s_online.address[0]) {
        char note[200];
        snprintf(note, sizeof note, "Joining the %s server", game->name);
        Dkc1ModsNotify(note);
      }
      *cur = 0;
    } else {
      snprintf(s_online.message, sizeof s_online.message, "Cannot join: %s", error);
    }
  }
}

void Dkc1ModMenuOpenRetroAchievements(void) {
#ifdef DKC1_HAVE_RCHEEVOS
  if (!s_menu.open) Dkc1ModMenuOpen();
  if (s_menu.open) RaOpen();
#endif
}

bool Dkc1ModMenuWantsText(void) {
  if (s_menu.open && s_menu.page == kPageOnline && s_online.field >= 0) return true;
#ifdef DKC1_HAVE_RCHEEVOS
  return s_menu.open && s_menu.page == kPageRa && s_ra.field >= 0;
#else
  return false;
#endif
}

void Dkc1ModMenuText(const char *utf8) {
  if (s_menu.open && s_menu.page == kPageOnline && s_online.field >= 0) {
    OnlineText(utf8);
    return;
  }
#ifdef DKC1_HAVE_RCHEEVOS
  if (!Dkc1ModMenuWantsText() || !utf8) return;
  char *text = s_ra.field == 0 ? s_ra.user : s_ra.password;
  const size_t size = s_ra.field == 0 ? sizeof s_ra.user : sizeof s_ra.password;
  const size_t n = strlen(text), add = strlen(utf8);
  if (s_ra.field == 0 && strchr(utf8, ' ')) return; /* user names have none */
  if (n + add < size) memcpy(text + n, utf8, add + 1);
#else
  (void)utf8;
#endif
}

bool Dkc1ModMenuIsOpen(void) { return s_menu.open; }
static bool s_menu_open_flag(void) { return s_menu.open; }
void Dkc1ModMenuOpen(void) {
  if (!s_initialized) return;
  s_menu.open = true;
  s_menu.page = kPageMain;
  s_menu.reset_armed = false;
}
void Dkc1ModMenuClose(void) {
  s_menu.open = false;
  s_menu.launcher = false;
  s_menu.capture = -1;
  s_online.field = -1;
#ifdef DKC1_HAVE_RCHEEVOS
  s_ra.field = -1;
  RaWipePassword();
#endif
}

static void InvokeOption(Mod *m, Option *o) {
  if (!m->L) return;
  if (o->kind != kOptButton) {
    char key[64], value[16];
    OptionKey(o, key, sizeof key);
    snprintf(value, sizeof value, "%d", o->value);
    StorageSet(m, key, value);
  }
  lua_rawgeti(m->L, LUA_REGISTRYINDEX, o->ref);
  int n = 0;
  if (o->kind == kOptCheckbox) { lua_pushboolean(m->L, o->value); n = 1; }
  else if (o->kind == kOptSlider) { lua_pushinteger(m->L, o->value); n = 1; }
  CallMod(m, n, 0, kCallBudget);
}

static void ToggleMod(Mod *m) {
  char other[96];
  if (!m->enabled && IncompatibleWithEnabled(m, other, sizeof other)) {
    char note[200];
    snprintf(note, sizeof note, "'%s' is incompatible with '%s'", m->name, other);
    Dkc1ModsNotify(note);
    return;
  }
  m->enabled = !m->enabled;
  if (m->enabled) {
    if (ModLoad(m)) {
      /* Fire the load hook for this mod alone. */
      for (int h = 0; m->L && h < m->hook_count[kHookModsLoaded]; h++) {
        lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->hooks[kHookModsLoaded][h]);
        CallMod(m, 0, 0, kCallBudget);
      }
    }
  } else {
    ModUnload(m);
    m->errored = false;
    m->error[0] = 0;
  }
  SaveEnabledList();
}

void Dkc1ModMenuInput(int action) {
  if (!s_menu.open) return;
  int *cur = &s_menu.cursor[s_menu.page];
#ifdef DKC1_HAVE_RCHEEVOS
  if (s_menu.page == kPageRa) {
    RaInput(action, cur);
    return;
  }
#endif
  if (s_menu.page == kPageOnline) {
    OnlineInput(action, cur);
    return;
  }
  if (s_menu.capture >= 0) return; /* the host sends the press elsewhere */
  if (s_menu.page == kPageSettings || s_menu.page == kPageSettingList) {
    SettingsInput(action, cur);
    return;
  }
  if (action == kDkc1ModMenuErase) action = kDkc1ModMenuBack;
  /* Reset Game asks once more; anything but A on it again cancels. */
  const bool was_armed = s_menu.reset_armed;
  s_menu.reset_armed = false;
  int main_ids[kMainCount];
  const int main_count = MainItems(main_ids);
  int count = s_menu.page == kPageMain ? main_count
            : s_menu.page == kPageMods ? s_list_count
            : (s_menu.mod < s_list_count ? s_mods[s_menu.mod].option_count : 0);
  if (action == kDkc1ModMenuBack) {
    if (s_menu.page == kPageMain) {
      if (!s_menu.launcher) s_menu.open = false; /* the start menu stays */
    } else s_menu.page = s_menu.page == kPageOptions ? kPageMods : kPageMain;
    return;
  }
  if (action == kDkc1ModMenuUp && count) *cur = (*cur + count - 1) % count;
  if (action == kDkc1ModMenuDown && count) *cur = (*cur + 1) % count;
  if (*cur >= count) *cur = count ? count - 1 : 0;
  if (s_menu.page == kPageMain && action == kDkc1ModMenuAccept) {
    const int id = main_ids[*cur];
    if (id == kMainContinue) Dkc1ModMenuClose();
    else if (id == kMainOptions) s_menu.page = kPageSettings;
    else if (id == kMainQuit) s_config.quit();
    else if (id == kMainMods) s_menu.page = kPageMods;
    else if (id == kMainOnline) OnlineOpen();
#ifdef DKC1_HAVE_RCHEEVOS
    else if (id == kMainRa) RaOpen();
#endif
    else if (id == kMainReset) {
      if (was_armed) s_config.reset_game();
      else s_menu.reset_armed = true;
    }
    else if (id == kMainReload) Dkc1ModsReload();
    else if (id == kMainFolder) s_config.open_folder(s_dirs[0]);
  } else if (s_menu.page == kPageMods && count) {
    Mod *m = &s_mods[*cur];
    if (action == kDkc1ModMenuAccept) ToggleMod(m);
    else if (action == kDkc1ModMenuRight && m->L && m->option_count) {
      s_menu.mod = *cur;
      s_menu.page = kPageOptions;
      s_menu.cursor[kPageOptions] = 0;
    }
  } else if (s_menu.page == kPageOptions && count) {
    Mod *m = &s_mods[s_menu.mod];
    Option *o = &m->options[*cur];
    if (o->kind == kOptSlider &&
        (action == kDkc1ModMenuLeft || action == kDkc1ModMenuRight)) {
      const int step = o->max - o->min > 40 ? (o->max - o->min) / 20 : 1;
      o->value += action == kDkc1ModMenuLeft ? -step : step;
      if (o->value < o->min) o->value = o->min;
      if (o->value > o->max) o->value = o->max;
      InvokeOption(m, o);
    } else if (action == kDkc1ModMenuAccept) {
      if (o->kind == kOptCheckbox) o->value = !o->value;
      InvokeOption(m, o);
    }
    if (!m->L) s_menu.page = kPageMods; /* the callback failed */
  }
}

static const uint32_t kMenuBg = 0x264a3220u;   /* wood brown, ~85% opaque: the font's black outline shows on it */
static const uint32_t kMenuHi = 0x00f0c030u;
static const uint32_t kMenuText = 0x00f0f0f0u;
static const uint32_t kMenuDim = 0x00909098u;
static const uint32_t kMenuErr = 0x00ff6060u;

/* Draws up to max_lines lines (none when color is kWrapCount) and returns
 * how many the text took. */
static const uint32_t kWrapCount = 0xffffffffu;
/* As WrapText, leaving out the first `skip` lines; counts them too. */
static int WrapTextFrom(const char *text, int x, int y, int max_width,
                        int skip, int max_lines, uint32_t color) {
  char line[128];
  const char *p = text;
  int l = 0;
  for (; l < skip + max_lines && *p; l++) {
    int n = FitText(p, max_width);
    if (p[n] && p[n] != '\n') {
      const int fit = n;
      while (n > 0 && p[n] != ' ') n--;
      if (n == 0) n = fit > 0 ? fit : 1;
    }
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    memcpy(line, p, (size_t)n);
    line[n] = 0;
    if (color != kWrapCount && l >= skip)
      DrawText(line, x, y + (l - skip) * kDkc1ModFontHeight, color, 1);
    p += n;
    while (*p == ' ') p++;
  }
  return l;
}
static int WrapText(const char *text, int x, int y, int max_width,
                    int max_lines, uint32_t color) {
  return WrapTextFrom(text, x, y, max_width, 0, max_lines, color);
}

/* Long menu texts move so they can be read: a line slides sideways, a
 * paragraph steps through its lines. Each waits a second, moves, waits at
 * the end and starts over; it starts from the beginning whenever the text
 * shown there changes (another row selected). */
enum { kMarqueeWait = 60, kMarqueeFramesPerPixel = 2, kPageFrames = 120 };
static struct {
  const void *key;
  int index;
  unsigned start;
} s_marquee, s_page;

static unsigned s_ui_tick; /* menu frames; DrawMenu counts them */

static unsigned MotionTime(void *slot, const void *key, int index) {
  struct { const void *key; int index; unsigned start; } *m = slot;
  if (m->key != key || m->index != index) {
    m->key = key;
    m->index = index;
    m->start = s_ui_tick;
  }
  return s_ui_tick - m->start;
}

/* Frames one slide of `text` takes in `width` (waits included); 0 when it
 * fits. */
static unsigned MarqueeCycle(const char *text, int width) {
  const int over = TextWidth(text, 1) - width;
  return over > 0 && width > 0
      ? 2 * kMarqueeWait + (unsigned)over * kMarqueeFramesPerPixel : 0;
}

/* One line in `width` pixels, at frame t of its slide; t < 0 (or a text
 * that fits) draws it still, cut to the width. */
static void DrawMarqueeAt(const char *text, int x, int y, int width,
                          uint32_t color, long t) {
  char line[256];
  const unsigned cycle = MarqueeCycle(text, width);
  if (!cycle || t < 0) {
    CopyString(line, sizeof line, text);
    if (cycle) line[FitText(line, width)] = 0;
    DrawText(line, x, y, color, 1);
    return;
  }
  const int over = TextWidth(text, 1) - width;
  const unsigned slide = (unsigned)over * kMarqueeFramesPerPixel;
  t %= (long)cycle;
  const int shift = t < kMarqueeWait ? 0
                  : t < kMarqueeWait + (long)slide
                      ? (int)((t - kMarqueeWait) / kMarqueeFramesPerPixel)
                      : over;
  const int x0 = s_clip_x0, x1 = s_clip_x1;
  s_clip_x0 = x;
  s_clip_x1 = x + width;
  DrawText(text, x - shift, y, color, 1);
  s_clip_x0 = x0;
  s_clip_x1 = x1;
}

/* One line in `width` pixels. When it does not fit: cut while `active` is
 * false, sliding when it is true (one sliding text at a time). */
static void DrawMarquee(const char *text, int x, int y, int width,
                        uint32_t color, bool active, const void *key, int index) {
  DrawMarqueeAt(text, x, y, width, color,
                active ? (long)MotionTime(&s_marquee, key, index) : -1);
}

/* A paragraph in `lines` lines; a longer one shows `lines` of them at a
 * time and steps down one every two seconds, then starts over. */
static void WrapTextPaged(const char *text, int x, int y, int max_width,
                          int lines, uint32_t color, const void *key, int index) {
  const int total = WrapText(text, 0, 0, max_width, 64, kWrapCount);
  int skip = 0;
  if (total > lines && lines > 0) {
    const int steps = total - lines; /* positions after the first */
    const unsigned cycle = (unsigned)(steps + 2) * kPageFrames;
    const unsigned t = MotionTime(&s_page, key, index) % cycle;
    skip = t < kPageFrames ? 0 : (int)(t / kPageFrames) - 1;
    if (skip > steps) skip = steps;
  }
  WrapTextFrom(text, x, y, max_width, skip, lines, color);
}

/* "[x]" / "[ ]" with the mark slot as wide as an x, so names line up in
 * the proportional font. Returns the x where the label continues. */
static int DrawCheckbox(int x, int y, bool checked, uint32_t color) {
  DrawText("[", x, y, color, 1);
  x += GlyphAdvance('[');
  if (checked) DrawText("x", x, y, color, 1);
  x += GlyphAdvance('x');
  DrawText("]", x, y, color, 1);
  return x + GlyphAdvance(']') + GlyphAdvance(' ');
}

/* ---- Donkey Kong 64 dressing (dkc1_dk64_assets.h); plain without it ---- */

/* Draws a texture scaled into dw x dh, averaging 4x4 samples per pixel;
 * shade 256 keeps the colours, lower darkens. */
static void DrawTextureColumns(const Dkc1Dk64Texture *t, int sx0, int sw,
                               int dx, int dy, int dw, int dh, bool flip,
                               int shade) {
  if (!t || sw <= 0 || dw <= 0 || dh <= 0) return;
  for (int iy = 0; iy < dh; iy++) {
    if (dy + iy < 0 || dy + iy >= s_canvas.h) continue;
    for (int ix = 0; ix < dw; ix++) {
      if (dx + ix < 0 || dx + ix >= s_canvas.w) continue;
      uint32_t r = 0, g = 0, b = 0, a = 0;
      for (int ky = 0; ky < 4; ky++) {
        const int sy = (int)(((int64_t)(iy * 4 + ky) * 2 + 1) * t->h / ((int64_t)dh * 8));
        for (int kx = 0; kx < 4; kx++) {
          int sx = (int)(((int64_t)(ix * 4 + kx) * 2 + 1) * sw / ((int64_t)dw * 8));
          sx = sx0 + (flip ? sw - 1 - sx : sx);
          const uint32_t p = t->px[sy * t->w + sx];
          if (!(p >> 24)) continue;
          r += (p >> 16) & 255;
          g += (p >> 8) & 255;
          b += p & 255;
          a++;
        }
      }
      if (!a) continue;
      r = r * (uint32_t)shade / (a * 256);
      g = g * (uint32_t)shade / (a * 256);
      b = b * (uint32_t)shade / (a * 256);
      const uint32_t alpha = a * 255 / 16;
      BlendPixel(dx + ix, dy + iy, ((255u - alpha) << 24) | r << 16 | g << 8 | b);
    }
  }
}

static void DrawTexture(const Dkc1Dk64Texture *t, int dx, int dy, int dw,
                        int dh, bool flip, int shade) {
  if (t) DrawTextureColumns(t, 0, t->w, dx, dy, dw, dh, flip, shade);
}

/* The menu art: DK64's from the user's ROM, else the free set baked into
 * the build (dkc1_menu_art.h), else NULL and the plain look. */
static const Dkc1Dk64Texture *MenuTex(int id) {
  const Dkc1Dk64Texture *t = Dkc1Dk64Get(id);
  return t ? t : Dkc1MenuArtGet(id);
}

static const Dkc1Dk64Glyph *MenuGlyph(char c) {
  return Dkc1Dk64Ready() ? Dkc1Dk64FontGlyph(c) : Dkc1MenuArtGlyph(c);
}

/* Text in the menu font, height pixels tall; usable only when every
 * character has a glyph (DK64's: capitals, digits, , . : ! - ' ? % &; the
 * free font adds / ( ) +). */
static bool DkTextUsable(const char *text) {
  for (const char *c = text; *c; c++)
    if (*c != ' ' && !MenuGlyph(*c)) return false;
  return true;
}

static int DkTextWidth(const char *text, int height) {
  int w = 0;
  for (const char *c = text; *c; c++) {
    const Dkc1Dk64Glyph *g = MenuGlyph(*c);
    w += (g ? g->w : 9) * height / kDk64FontHeight + 1;
  }
  return w > 0 ? w - 1 : 0;
}

/* The letters dance as in DK64's menus: each one bobs on a sine wave a
 * little behind its left neighbour. dance is the swing in pixels (0: still). */
static void DrawDkTextShaded(const char *text, int x, int y, int height,
                             int dance, int shade) {
  int i = 0;
  for (const char *c = text; *c; c++, i++) {
    const Dkc1Dk64Glyph *g = MenuGlyph(*c);
    const int gw = (g ? g->w : 9) * height / kDk64FontHeight;
    const double phase = (double)s_menu.tick * 0.11 - i * 0.6;
    const int dy = dance ? (int)lround(sin(phase) * dance) : 0;
    if (g) DrawTextureColumns(g->strip, g->x, g->w, x, y + dy, gw, height, false, shade);
    x += gw + 1;
  }
}

static void DrawDkText(const char *text, int x, int y, int height, int dance) {
  DrawDkTextShaded(text, x, y, height, dance, 256);
}

/* A page title: DK64's font when the ROM gave it, else the outlined game
 * font at the given scale. Returns the height used. */
static int DrawHeading(const char *text, int x, int y, int height, int scale) {
  if (DkTextUsable(text)) {
    DrawDkText(text, x, y, height, 1);
    return height;
  }
  DrawText(text, x, y, 0x00f0c030u, scale);
  return kDkc1ModFontHeight * scale;
}

/* A wooden panel: darkened DK64 planks inside a gold frame, or the plain
 * translucent fill. */
static void DrawPanel(int x, int y, int w, int h) {
  const Dkc1Dk64Texture *plank = MenuTex(kDk64TexPlank);
  if (!plank) {
    FillRect(x, y, w, h, 0x264a3220u);
    FillRect(x, y, w, 1, 0x00f0c030u);
    FillRect(x, y + h - 1, w, 1, 0x00f0c030u);
    return;
  }
  const int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
  const int x1 = x + w > s_canvas.w ? s_canvas.w : x + w;
  const int y1 = y + h > s_canvas.h ? s_canvas.h : y + h;
  for (int yy = y0; yy < y1; yy++) {
    const uint32_t *row = plank->px + ((yy - y) % plank->h) * plank->w;
    uint32_t *dst = (uint32_t *)(s_canvas.px + (size_t)yy * s_canvas.pitch);
    for (int xx = x0; xx < x1; xx++) {
      const uint32_t p = row[(xx - x) % plank->w];
      /* About 45% brightness: white text with its outline stays clear. */
      const uint32_t r = ((p >> 16) & 255) * 115 / 256;
      const uint32_t g = ((p >> 8) & 255) * 115 / 256;
      const uint32_t b = (p & 255) * 115 / 256;
      dst[xx] = (dst[xx] & 0xff000000u) | r << 16 | g << 8 | b;
    }
  }
  const uint32_t dark = 0x00180c04u, gold = 0x00d8a030u, light = 0x00f8d870u;
  FillRect(x, y, w, 1, dark);
  FillRect(x, y + h - 1, w, 1, dark);
  FillRect(x, y, 1, h, dark);
  FillRect(x + w - 1, y, 1, h, dark);
  FillRect(x + 1, y + 1, w - 2, 1, light);
  FillRect(x + 1, y + h - 2, w - 2, 1, gold);
  FillRect(x + 1, y + 1, 1, h - 2, gold);
  FillRect(x + w - 2, y + 1, 1, h - 2, gold);
  FillRect(x + 2, y + 2, w - 4, 1, dark);
  FillRect(x + 2, y + h - 3, w - 4, 1, dark);
  FillRect(x + 2, y + 2, 1, h - 4, dark);
  FillRect(x + w - 3, y + 2, 1, h - 4, dark);
}

/* The selection pointer in front of a menu row whose label starts at x+10:
 * DK64's flashing arrow turned to the right, or a ">". */
static void DrawPointer(bool selected, int x, int y) {
  if (!selected) return;
  const Dkc1Dk64Texture *arrow =
      MenuTex(kDk64TexArrowFirst + (int)(s_menu.tick / 3 % 11));
  if (arrow) DrawTexture(arrow, x - 6, y + 1, 16, 8, true, 256);
  else DrawText(">", x, y, 0x00f0c030u, 1);
}

/* The start menu's full-screen backdrop, scaled once per frame width. */
static uint32_t s_backdrop[kMaxFrameWidth * kFrameHeight];
static int s_backdrop_w;

static void DrawBackdrop(void) {
  const int w = s_canvas.w, h = s_canvas.h;
  const Dkc1Dk64Texture *wood = MenuTex(kDk64TexWood);
  if (s_backdrop_w != w) {
    uint8_t *saved_px = s_canvas.px;
    const size_t saved_pitch = s_canvas.pitch;
    s_canvas.px = (uint8_t *)s_backdrop;
    s_canvas.pitch = (size_t)w * 4;
    for (int y = 0; y < h; y++) /* plain: a dark brown gradient */
      for (int x = 0; x < w; x++)
        s_backdrop[y * w + x] = (uint32_t)(0x20 + y / 8) << 16 |
                                (uint32_t)(0x12 + y / 14) << 8 | 0x08;
    if (wood) {
      /* Cover: fill the frame, crop the longer side, keep proportions. */
      int dw = w, dh = wood->h * w / wood->w;
      if (dh < h) { dh = h; dw = wood->w * h / wood->h; }
      DrawTexture(wood, (w - dw) / 2, (h - dh) / 2, dw, dh, false, 230);
    }
    s_canvas.px = saved_px;
    s_canvas.pitch = saved_pitch;
    s_backdrop_w = w;
  }
  for (int y = 0; y < h; y++) {
    uint32_t *dst = (uint32_t *)(s_canvas.px + (size_t)y * s_canvas.pitch);
    for (int x = 0; x < w; x++)
      dst[x] = (dst[x] & 0xff000000u) | (s_backdrop[y * w + x] & 0xffffffu);
  }
}

/* Window-resolution icons (see Dkc1OverlaySprite). */
enum { kMaxSprites = 32 };
static Dkc1OverlaySprite s_sprites[kMaxSprites];
static int s_sprite_count;
static bool s_hires_sprites;

void Dkc1ModsSetHiresSprites(bool enabled) { s_hires_sprites = enabled; }
int Dkc1ModsOverlaySprites(const Dkc1OverlaySprite **sprites) {
  *sprites = s_sprites;
  return s_sprite_count;
}

#ifdef DKC1_HAVE_RCHEEVOS
/* Badge pixels are straight-alpha 0xAARRGGBB; BlendPixel wants 255 - alpha
 * in the top byte. Missing badges draw as a dim frame. With a presenter that
 * takes sprites, the source-resolution badge is handed over instead. */
static void DrawBadge(const char *key, int x, int y) {
  const int size = DKC1_RA_BADGE_SIZE;
  int fw = 0, fh = 0;
  const uint32_t *full = s_hires_sprites && s_sprite_count < kMaxSprites
      ? Dkc1AchievementsBadgeFull(key, &fw, &fh) : NULL;
  if (full) {
    Dkc1OverlaySprite *sp = &s_sprites[s_sprite_count++];
    sp->px = full;
    sp->w = fw;
    sp->h = fh;
    sp->x = x;
    sp->y = y;
    sp->size = size;
    sp->clip_y0 = 0;
    sp->clip_y1 = s_canvas.h;
    return;
  }
  const uint32_t *px = Dkc1AchievementsBadge(key);
  if (!px) {
    FillRect(x, y, size, size, 0x80000000u);
    FillRect(x, y, size, 1, 0x00606068u);
    FillRect(x, y + size - 1, size, 1, 0x00606068u);
    FillRect(x, y, 1, size, 0x00606068u);
    FillRect(x + size - 1, y, 1, size, 0x00606068u);
    return;
  }
  for (int iy = 0; iy < size; iy++)
    for (int ix = 0; ix < size; ix++) {
      const uint32_t p = px[iy * size + ix];
      const uint32_t a = p >> 24;
      if (a) BlendPixel(x + ix, y + iy, ((255u - a) << 24) | (p & 0xffffffu));
    }
}

#endif

static void DrawTextField(int x, int y, int w, const char *label,
                          const char *value, bool secret, bool selected,
                          bool editing) {
  DrawPointer(selected, x, y);
  DrawText(label, x + 10, y, selected ? kMenuHi : kMenuText, 1);
  const int fx = x + 70, fw = w - 70;
  FillRect(fx, y - 2, fw, 13, editing ? 0x30000000u : 0x70000000u);
  FillRect(fx, y + 10, fw, 1, editing ? kMenuHi : kMenuDim);
  char shown[160];
  if (secret) {
    size_t n = 0;
    for (const char *p = value; *p && n + 1 < sizeof shown; p++)
      if ((*p & 0xc0) != 0x80) shown[n++] = '*';
    shown[n] = 0;
  } else {
    CopyString(shown, sizeof shown, value);
  }
  if (editing && ((snes_frame_counter / 20) & 1)) {
    const size_t n = strlen(shown);
    if (n + 1 < sizeof shown) { shown[n] = '_'; shown[n + 1] = 0; }
  }
  const char *start = shown; /* keep the end of long text visible */
  while (*start && FitText(start, fw - 6) < (int)strlen(start)) start++;
  DrawText(start, fx + 3, y, kMenuText, 1);
}

#ifdef DKC1_HAVE_RCHEEVOS
static void DrawRaPage(void) {
  const int w = s_canvas.w, h = s_canvas.h;
  const int panel_w = w - 16 < 320 ? w - 16 : 320;
  const int x0 = (w - panel_w) / 2, y0 = 8, panel_h = h - 16;
  DrawPanel(x0, y0, panel_w, panel_h);
  const int tx = x0 + 8, max_width = panel_w - 16;
  int y = y0 + 5;
  Dkc1RaStatus st;
  Dkc1AchievementsGetStatus(&st);
  const char *heading = "RetroAchievements";
  DrawHeading(heading, tx, y - 2, 14, 1);
  const int heading_w = DkTextUsable(heading) ? DkTextWidth(heading, 14)
                                              : TextWidth(heading, 1);

  if (st.login == kDkc1RaDisabled) {
    WrapText("RetroAchievements is off in this session "
             "(DKC1_RETROACHIEVEMENTS=0).", tx, y + 20, max_width, 3, kMenuText);
    WrapText("B: back", tx, y0 + panel_h - 14, max_width, 1, kMenuDim);
    return;
  }
  /* Coming back from the login form: start at the top of the list. */
  if ((st.login == kDkc1RaLoggedIn) != s_ra.was_logged_in) {
    s_ra.was_logged_in = st.login == kDkc1RaLoggedIn;
    s_menu.cursor[kPageRa] = 0;
    s_ra.first = 0;
  }
  const int cur = s_menu.cursor[kPageRa];
  if (st.login != kDkc1RaLoggedIn) {
    y += 16;
    WrapText("Log in with your retroachievements.org account to earn "
             "achievements (softcore). Only a session token is saved.",
             tx, y, max_width, 3, kMenuDim);
    y += 36;
    const bool busy = st.login == kDkc1RaLoggingIn;
    DrawTextField(tx, y, max_width, "User", s_ra.user, false,
                  !busy && cur == 0, s_ra.field == 0);
    y += 18;
    DrawTextField(tx, y, max_width, "Password", s_ra.password, true,
                  !busy && cur == 1, s_ra.field == 1);
    y += 20;
    DrawPointer(!busy && cur == 2, tx, y);
    DrawText(busy ? "Logging in..." : "Log in", tx + 10, y,
             busy ? kMenuDim : cur == 2 ? kMenuHi : kMenuText, 1);
    y += 18;
    const char *msg = s_ra.message[0] ? s_ra.message : st.error;
    if (msg[0]) WrapText(msg, tx, y, max_width, 3, kMenuErr);
    WrapText(s_ra.field >= 0 ? "Type, then Enter: next   Esc: stop editing"
                             : "A/Enter: edit or log in   B: back",
             tx, y0 + panel_h - 14, max_width, 1, kMenuDim);
    return;
  }

  /* The player beside the heading when both fit, else on a row of its own
   * below it (narrow frames, long names), never over the heading or past
   * the panel. */
  char line[200];
  snprintf(line, sizeof line, "%s  (%u points)", st.user, st.score);
  const int uw = TextWidth(line, 1);
  if (heading_w + 10 + uw <= max_width) {
    DrawText(line, tx + max_width - uw, y, kMenuText, 1);
  } else {
    y += 15;
    line[FitText(line, max_width)] = 0;
    DrawText(line, tx, y, kMenuText, 1);
  }
  y += 13;
  if (!st.game_loaded) {
    WrapText(st.error[0] ? st.error : "Loading the game's achievements...",
             tx, y, max_width, 2, st.error[0] ? kMenuErr : kMenuDim);
    y += 24;
  } else {
    DrawMarquee(st.game, tx, y, max_width, kMenuText, false, &s_ra, 0);
    y += 12;
    snprintf(line, sizeof line, "%u of %u unlocked   %u of %u points%s",
             st.unlocked, st.total, st.points_unlocked, st.points_total,
             st.waiting_for_mods ? "   (waiting: a mod is changing memory)" : "");
    line[FitText(line, max_width)] = 0;
    DrawText(line, tx, y, kMenuDim, 1);
    y += 11;
    FillRect(tx, y, max_width, 3, 0x60000000u);
    if (st.total)
      FillRect(tx, y, (int)((uint64_t)max_width * st.unlocked / st.total), 3, kMenuHi);
    y += 7;
  }
  s_ra.row_count = Dkc1AchievementsList(s_ra.rows, kRaMaxRows);

  /* Items: 0 = Log out, then one per row. Keep the cursor in view. */
  const int list_top = y, list_bottom = y0 + panel_h - 18;
  const int count = 1 + s_ra.row_count;
  int sel = cur < count ? cur : count - 1;
  #define RA_ITEM_H(i) ((i) == 0 ? 14 : s_ra.rows[(i) - 1].header ? 13 : 28)
  if (sel < s_ra.first) s_ra.first = sel;
  for (;;) {
    int used = 0;
    for (int i = s_ra.first; i <= sel; i++) used += RA_ITEM_H(i);
    if (used <= list_bottom - list_top || s_ra.first >= sel) break;
    s_ra.first++;
  }
  y = list_top;
  for (int i = s_ra.first; i < count; i++) {
    const int ih = RA_ITEM_H(i);
    if (y + ih > list_bottom) break;
    const bool selected = i == sel;
    if (i == 0) {
      DrawPointer(selected, tx, y);
      DrawText("Log out", tx + 10, y, selected ? kMenuHi : kMenuText, 1);
    } else {
      const Dkc1RaRow *r = &s_ra.rows[i - 1];
      if (r->header) {
        const int lw = TextWidth(r->title, 1);
        FillRect(tx, y + 5, 8, 1, kMenuDim);
        FillRect(tx + 14 + lw, y + 5, max_width - 14 - lw, 1, kMenuDim);
        DrawText(r->title, tx + 11, y, selected ? kMenuHi : kMenuHi, 1);
      } else {
        if (selected) FillRect(tx - 3, y - 1, max_width + 6, ih - 2, 0xb0f0c030u);
        DrawBadge(r->badge, tx + 1, y + 1);
        const int lx = tx + DKC1_RA_BADGE_SIZE + 6;
        const int text_w = max_width - DKC1_RA_BADGE_SIZE - 6;
        char pts[32];
        if (r->progress[0] && !r->unlocked)
          snprintf(pts, sizeof pts, "%s  %u", r->progress, r->points);
        else
          snprintf(pts, sizeof pts, "%u", r->points);
        const int pw = TextWidth(pts, 1);
        DrawText(pts, tx + max_width - pw, y + 1, r->unlocked ? kMenuHi : kMenuDim, 1);
        /* The chosen row's title and description slide when cut, one
         * after the other. */
        const int title_w = text_w - pw - 6;
        const unsigned title_cycle = MarqueeCycle(r->title, title_w);
        const unsigned about_cycle = MarqueeCycle(r->description, text_w);
        long t_title = -1, t_about = -1;
        if (selected && title_cycle + about_cycle) {
          const long t = (long)(MotionTime(&s_marquee, s_ra.rows, i) %
                                (title_cycle + about_cycle));
          if (t < (long)title_cycle) t_title = t;
          else t_about = t - (long)title_cycle;
        }
        DrawMarqueeAt(r->title, lx, y + 1, title_w,
                      r->unlocked ? kMenuText : 0x00c8c8c8u, t_title);
        DrawMarqueeAt(r->description, lx, y + 13, text_w, kMenuDim, t_about);
      }
    }
    y += ih;
  }
  #undef RA_ITEM_H
  const char *foot = "Up/Down: scroll   </>: page   A: select   B: back";
  if (TextWidth(foot, 1) > max_width) foot = "</>: page   A: select   B: back";
  WrapText(foot, tx, y0 + panel_h - 14, max_width, 1, kMenuDim);
}

/* Unlock popup: slides up from the bottom edge (notices use the top) and
 * stays about five seconds. */
enum { kPopupFrames = 300, kPopupSlide = 12 };
static struct {
  Dkc1RaPopup p;
  int frames;
} s_popup;

static bool PopupNeeded(void) {
  return s_popup.frames > 0 || Dkc1AchievementsHasPopup();
}

static void DrawPopup(bool advance) {
  if (s_popup.frames <= 0) {
    if (!advance || !Dkc1AchievementsTakePopup(&s_popup.p)) return;
    s_popup.frames = kPopupFrames;
  }
  const int pw = s_canvas.w - 16 < 240 ? s_canvas.w - 16 : 240, ph = 38;
  const int elapsed = kPopupFrames - s_popup.frames;
  const int rest = s_canvas.h - ph - 8;
  int y = rest;
  if (elapsed < kPopupSlide) y = s_canvas.h - (s_canvas.h - rest) * elapsed / kPopupSlide;
  else if (s_popup.frames < kPopupSlide)
    y = s_canvas.h - (s_canvas.h - rest) * s_popup.frames / kPopupSlide;
  const int x = (s_canvas.w - pw) / 2;
  DrawPanel(x, y, pw, ph);
  DrawBadge(s_popup.p.badge, x + 7, y + (ph - DKC1_RA_BADGE_SIZE) / 2);
  const int tx = x + DKC1_RA_BADGE_SIZE + 14, tw = pw - DKC1_RA_BADGE_SIZE - 20;
  char line[200];
  char pts[24];
  snprintf(pts, sizeof pts, "%u pts", s_popup.p.points);
  const int pw_text = TextWidth(pts, 1);
  DrawText(pts, x + pw - 6 - pw_text, y + 3, kMenuText, 1);
  CopyString(line, sizeof line, "Achievement unlocked");
  line[FitText(line, tw - pw_text - 6)] = 0;
  DrawText(line, tx, y + 3, kMenuHi, 1);
  CopyString(line, sizeof line, s_popup.p.title);
  line[FitText(line, tw)] = 0;
  DrawText(line, tx, y + 14, kMenuText, 1);
  CopyString(line, sizeof line, s_popup.p.description);
  line[FitText(line, tw)] = 0;
  DrawText(line, tx, y + 25, kMenuDim, 1);
  if (advance) s_popup.frames--;
}
#endif

/* Where a player is, for the player list. */
static void OnlineWhere(const Dkc1NetPlayerState *st, bool known, char *out, size_t size) {
  if (!known) { snprintf(out, size, "..."); return; }
  if (!st->in_level) { snprintf(out, size, "Not in a level"); return; }
  const EntranceInfo *e = FindEntrance(st->entrance & 0xff);
  if (e && e->name[0]) snprintf(out, size, "%s", e->name);
  else snprintf(out, size, "Level $%02X", st->entrance & 0xff);
}

static void DrawOnlinePage(void) {
  const int w = s_canvas.w, h = s_canvas.h;
  const int panel_w = w - 16 < 320 ? w - 16 : 320;
  const int x0 = (w - panel_w) / 2, y0 = 8, panel_h = h - 16;
  DrawPanel(x0, y0, panel_w, panel_h);
  const int tx = x0 + 8, max_width = panel_w - 16;
  int y = y0 + 5;
  DrawHeading("Online", tx, y - 2, 14, 1);
  const Dkc1NetMode mode = Dkc1NetGetMode();
  char line[200];
  if (mode == kDkc1NetOff) snprintf(line, sizeof line, "Offline");
  else if (mode == kDkc1NetConnecting) snprintf(line, sizeof line, "Connecting...");
  else if (mode == kDkc1NetHosting) snprintf(line, sizeof line, "Hosting, port %s", s_online.port);
  else snprintf(line, sizeof line, "Player %d", Dkc1NetLocalId() + 1);
  const int lw = TextWidth(line, 1);
  DrawText(line, x0 + panel_w - 8 - lw, y, kMenuText, 1);
  y += 16;
  const int cur = s_menu.cursor[kPageOnline];
  const bool shared = Dkc1NetShared();
  if (mode == kDkc1NetOff) {
    DrawTextField(tx, y, max_width, "Name", s_online.name, false,
                  cur == kOnlineName, s_online.field == kOnlineName);
    y += 16;
    DrawTextField(tx, y, max_width, "Address", s_online.address, false,
                  cur == kOnlineAddress, s_online.field == kOnlineAddress);
    y += 16;
    DrawTextField(tx, y, max_width, "Port", s_online.port, false,
                  cur == kOnlinePort, s_online.field == kOnlinePort);
    y += 17;
    {
      const Mod *game = OnlineModeMod();
      char label[160];
      snprintf(label, sizeof label, "Game mode: < %s >", game ? game->name : "Free play");
      DrawPointer(cur == kOnlineMode, tx, y);
      DrawMarquee(label, tx + 10, y, max_width - 10,
                  cur == kOnlineMode ? kMenuHi : kMenuText, cur == kOnlineMode, &s_online, 1);
      y += 13;
    }
    DrawPointer(cur == kOnlineShared, tx, y);
    int lx = DrawCheckbox(tx + 10, y, shared, cur == kOnlineShared ? kMenuHi : kMenuText);
    DrawText("Shared world (when you host)", lx, y, cur == kOnlineShared ? kMenuHi : kMenuText, 1);
    y += 12;
    /* Narrow (4:3) frames need a third line. */
    y += 4 + kDkc1ModFontHeight *
         WrapText("Level progress, defeated enemies and taken items are shared "
                  "by everyone in the game.", tx + 10, y, max_width - 10, 3, kMenuDim);
    DrawPointer(cur == kOnlineHost, tx, y);
    DrawText("Host a game", tx + 10, y, cur == kOnlineHost ? kMenuHi : kMenuText, 1);
    y += 13;
    DrawPointer(cur == kOnlineJoin, tx, y);
    DrawText("Join the address above", tx + 10, y, cur == kOnlineJoin ? kMenuHi : kMenuText, 1);
    y += 15;
    if (s_online.message[0]) WrapText(s_online.message, tx, y, max_width, 2, kMenuErr);
    else WrapText("Up to 16 players. The host forwards its UDP port on the "
                  "router; the others type its address.", tx, y, max_width, 3, kMenuDim);
  } else {
    DrawPointer(cur == kOnlineSharedOn, tx, y);
    const uint32_t c = cur == kOnlineSharedOn ? kMenuHi : kMenuText;
    int lx = DrawCheckbox(tx + 10, y, shared, c);
    DrawText(mode == kDkc1NetHosting ? "Shared world" : "Shared world (set by the host)", lx, y, c, 1);
    y += 12;
    {
      const Mod *game = s_net_game_mode[0] ? FindMod(s_net_game_mode) : NULL;
      snprintf(line, sizeof line, "Game mode: %s",
               !s_net_game_mode[0] ? "Free play" : game ? game->name : s_net_game_mode);
      DrawMarquee(line, tx + 10, y, max_width - 10, kMenuDim, false, &s_online, 2);
      y += 13;
    }
    DrawTextField(tx, y, max_width, "Chat", s_online.chat, false,
                  cur == kOnlineChat, s_online.field == kOnlineChat);
    y += 16;
    DrawPointer(cur == kOnlineLeave, tx, y);
    DrawText("Leave", tx + 10, y, cur == kOnlineLeave ? kMenuHi : kMenuText, 1);
    y += 14;
    if (s_online.message[0]) {
      WrapText(s_online.message, tx, y, max_width, 1, kMenuErr);
      y += 11;
    }
    FillRect(tx, y + 2, max_width, 1, kMenuDim);
    y += 6;
    /* Players: two columns of eight. */
    const int col_w = max_width / 2;
    int shown = 0;
    for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
      const Dkc1NetPeer *p = Dkc1NetGetPeer(i);
      if (!p) continue;
      const bool me = i == Dkc1NetLocalId();
      const Dkc1NetPlayerState *st = me ? &s_net_local : &p->state;
      char where[64];
      OnlineWhere(st, me || p->has_state, where, sizeof where);
      const int cx = tx + (shown / 8) * col_w, cy = y + (shown % 8) * 11;
      snprintf(line, sizeof line, "%d %s%s", i + 1, p->name, me ? "*" : "");
      DrawText(line, cx, cy, 0x00000000u | kGhostColors[i], 1);
      const int nw = TextWidth(line, 1) + 6;
      CopyString(line, sizeof line, where);
      line[FitText(line, col_w - nw - 4)] = 0;
      DrawText(line, cx + nw, cy, kMenuDim, 1);
      shown++;
    }
  }
  WrapText(s_online.field >= 0 ? "Type, then Enter   Esc: stop editing"
                               : "A/Enter: select   B: back",
           tx, y0 + panel_h - 14, max_width, 1, kMenuDim);
}

static const char *const kCategoryNames[kDkc1SettingCategoryCount] = {
    "Graphics", "Audio", "Controls", "Gameplay"};
static const char *const kCategoryHints[kDkc1SettingCategoryCount] = {
    "Aspect ratio, filters, window and full screen.",
    "Sound on or off and the volume.",
    "Keyboard keys and controller buttons.",
    "Partner celebration, the start menu and more."};

/* The n-th "|"-separated choice. */
static void ChoiceText(const char *choices, int n, char *out, size_t size) {
  const char *p = choices ? choices : "";
  for (; n > 0 && *p; p++) if (*p == '|') n--;
  size_t len = strcspn(p, "|");
  if (len >= size) len = size - 1;
  memcpy(out, p, len);
  out[len] = 0;
}

static void DrawSettingsPage(int x0, int y0, int panel_w, int panel_h) {
  const int tx = x0 + 10, max_width = panel_w - 20;
  int y = y0 + 8;
  if (s_menu.page == kPageSettings) {
    DrawHeading("OPTIONS", tx, y, 20, 2);
    y += 30;
    for (int i = 0; i < kDkc1SettingCategoryCount; i++) {
      const bool sel = s_menu.cursor[kPageSettings] == i;
      DrawPointer(sel, tx, y);
      DrawText(kCategoryNames[i], tx + 10, y, sel ? kMenuHi : kMenuText, 1);
      y += 14;
    }
    WrapText(kCategoryHints[s_menu.cursor[kPageSettings]], tx, y + 8,
             max_width, 2, kMenuDim);
    WrapText("A: open   B: back", tx, y0 + panel_h - 15, max_width, 1, kMenuDim);
    return;
  }
  const Dkc1HostSettings *hs = s_config.settings;
  DrawHeading(kCategoryNames[s_menu.category], tx, y, 20, 2);
  y += 30;
  int rows[64];
  const int count = SettingRows(s_menu.category, rows, 64);
  const int cur = s_menu.cursor[kPageSettingList];
  const int row_h = 12, visible = (y0 + panel_h - 20 - y) / row_h;
  if (cur < s_menu.first) s_menu.first = cur;
  if (cur >= s_menu.first + visible) s_menu.first = cur - visible + 1;
  if (s_menu.capture >= 0 && ++s_menu.capture_frames > 600) s_menu.capture = -1;
  for (int r = s_menu.first; r < count && r < s_menu.first + visible; r++) {
    const int index = rows[r];
    const Dkc1HostSetting *it = &hs->items[index];
    const bool sel = r == cur;
    const uint32_t color = sel ? kMenuHi : kMenuText;
    DrawPointer(sel, tx, y);
    char value[96] = "";
    const int v = hs->get(index);
    if (it->kind == kDkc1SettingChoice) {
      char c[64];
      ChoiceText(it->choices, v, c, sizeof c);
      snprintf(value, sizeof value, sel ? "< %s >" : "%s", c);
    } else if (it->kind == kDkc1SettingRange) {
      snprintf(value, sizeof value, sel ? "< %d >" : "%d", v);
    } else if (it->kind == kDkc1SettingKey || it->kind == kDkc1SettingButton) {
      if (s_menu.capture == index)
        snprintf(value, sizeof value, (s_menu.tick / 20) & 1 ? "Press %s..." : "",
                 it->kind == kDkc1SettingKey ? "a key" : "a button");
      else if (hs->describe)
        hs->describe(index, value, sizeof value);
    }
    const int vw = TextWidth(value, 1);
    char label[96];
    CopyString(label, sizeof label, it->label);
    label[FitText(label, max_width - 16 - vw)] = 0;
    DrawText(label, tx + 10, y, color, 1);
    DrawText(value, tx + max_width - vw, y, s_menu.capture == index ? kMenuHi : color, 1);
    y += row_h;
  }
  if (count > visible) { /* scroll marks */
    if (s_menu.first > 0) DrawText("^", x0 + panel_w - 12, y0 + 38, kMenuDim, 1);
    if (s_menu.first + visible < count)
      DrawText("v", x0 + panel_w - 12, y0 + panel_h - 28, kMenuDim, 1);
  }
  const char *help = s_menu.capture >= 0
      ? (Dkc1ModMenuCaptureWantsKey() ? "Press the new key   Esc: cancel"
                                      : "Press the new button   Esc: cancel")
      : s_menu.category == kDkc1SettingControls ? "A: change   B: back"
                                                : "</>: change   B: back";
  WrapText(help, tx, y0 + panel_h - 15, max_width, 1, kMenuDim);
}

/* The start menu's first page: title over the backdrop, then the entries. */
static void DrawLauncherMain(void) {
  const int w = s_canvas.w, h = s_canvas.h;
  const char *title = "BANANA SLAMMA";
  const char *sub = "DONKEY KONG COUNTRY";
  if (DkTextUsable(title)) {
    int th = 34; /* shrink to fit 4:3 */
    while (th > 12 && DkTextWidth(title, th) > w - 16) th--;
    DrawDkText(title, (w - DkTextWidth(title, th)) / 2, 8, th, th / 7);
    DrawDkText(sub, (w - DkTextWidth(sub, 13)) / 2, 8 + th + 5, 13, 1);
  } else {
    DrawText("Banana Slamma", (w - TextWidth("Banana Slamma", 2)) / 2, 14, kMenuHi, 2);
    DrawText("Donkey Kong Country", (w - TextWidth("Donkey Kong Country", 1)) / 2,
             40, kMenuText, 1);
  }
  int ids[kMainCount];
  const int n = MainItems(ids);
  /* By name, so a new entry in the enum cannot shift them (an unnamed one
   * reads as "" here, never NULL). */
  const char *names[kMainCount] = {
      [kMainContinue] = "Play", [kMainOptions] = "Options", [kMainMods] = "Mods",
      [kMainOnline] = "Online", [kMainRa] = "RetroAchievements", [kMainQuit] = "Quit"};
  /* The rows use DK64's font too (capitals only, as in its menus), the
   * chosen one in full colour with its letters dancing; the outlined game
   * font stays as the fallback without the DK64 ROM. */
  const char *dk[kMainCount] = {
      [kMainContinue] = "PLAY", [kMainOptions] = "OPTIONS", [kMainMods] = "MODS",
      [kMainOnline] = "ONLINE", [kMainRa] = "RETROACHIEVEMENTS", [kMainQuit] = "QUIT"};
  for (int i = 0; i < kMainCount; i++) {
    if (!names[i]) names[i] = "";
    if (!dk[i]) dk[i] = "";
  }
  bool use_dk = true;
  for (int i = 0; i < n; i++) use_dk = use_dk && DkTextUsable(dk[ids[i]]);
  const int dk_h = 12;
  int widest = 0;
  for (int i = 0; i < n; i++) {
    const int lw = use_dk ? DkTextWidth(dk[ids[i]], dk_h) : TextWidth(names[ids[i]], 1);
    if (lw > widest) widest = lw;
  }
  const int row_h = use_dk ? 17 : 15, panel_h = n * row_h + 16;
  int panel_w = widest + 40 > 150 ? widest + 40 : 150;
  if (panel_w > w - 8) panel_w = w - 8;
  const int x0 = (w - panel_w) / 2, y0 = 60 + (h - 60 - 24 - panel_h) / 2;
  DrawPanel(x0, y0, panel_w, panel_h);
  int y = y0 + 9;
  for (int i = 0; i < n; i++) {
    const bool sel = s_menu.cursor[kPageMain] == i;
    if (use_dk) {
      const int lx = x0 + (panel_w - DkTextWidth(dk[ids[i]], dk_h)) / 2;
      DrawPointer(sel, lx - 10, y + (dk_h - 10) / 2);
      DrawDkTextShaded(dk[ids[i]], lx, y - 1, dk_h, sel ? 1 : 0, sel ? 256 : 170);
    } else {
      const int lx = x0 + (panel_w - TextWidth(names[ids[i]], 1)) / 2;
      DrawPointer(sel, lx - 10, y);
      DrawText(names[ids[i]], lx, y, sel ? kMenuHi : kMenuText, 1);
    }
    y += row_h;
  }
  const char *foot = "A/Enter: select";
  const char *dk_foot = "A OR ENTER: SELECT"; /* the font has no slash */
  if (use_dk && DkTextUsable(dk_foot))
    DrawDkTextShaded(dk_foot, (w - DkTextWidth(dk_foot, 9)) / 2, h - 14, 9, 0, 200);
  else
    DrawText(foot, (w - TextWidth(foot, 1)) / 2, h - 14, kMenuDim, 1);
}

static void DrawMenu(void) {
  const int w = s_canvas.w, h = s_canvas.h;
  s_menu.tick++;
  s_ui_tick++;
  if (s_menu.launcher) {
    if (s_launcher_live) FillRect(0, 0, w, h, 0x90000000u); /* dim the scene a little */
    else DrawBackdrop();
    if (s_menu.page == kPageMain) {
      DrawLauncherMain();
      return;
    }
  }
  if (s_menu.page == kPageSettings || s_menu.page == kPageSettingList) {
    const int panel_w = w - 16 < 280 ? w - 16 : 280;
    DrawPanel((w - panel_w) / 2, 10, panel_w, h - 20);
    DrawSettingsPage((w - panel_w) / 2, 10, panel_w, h - 20);
    return;
  }
  const int panel_w = w < 248 ? w - 8 : 240;
  const int x0 = (w - panel_w) / 2, y0 = 12;
  const int panel_h = h - 24;
  DrawPanel(x0, y0, panel_w, panel_h);
  const int tx = x0 + 8;
  int y = y0 + 6;
  const int max_width = panel_w - 16;
  const int rows = 12;
  if (s_menu.page == kPageMain) {
    DrawHeading("MENU", tx, y, 20, 2);
    y += 28;
    char mods_label[64];
    snprintf(mods_label, sizeof mods_label, "Mods (%d of %d enabled)",
             ListedEnabledCount(), s_list_count);
    char online_label[64];
    const Dkc1NetMode net = Dkc1NetGetMode();
    int players = 0;
    for (int i = 0; i < kDkc1NetMaxPlayers; i++) players += Dkc1NetGetPeer(i) != NULL;
    if (net == kDkc1NetOff) snprintf(online_label, sizeof online_label, "Online");
    else if (net == kDkc1NetConnecting) snprintf(online_label, sizeof online_label, "Online (connecting)");
    else snprintf(online_label, sizeof online_label, "Online (%d player%s%s)", players,
                  players == 1 ? "" : "s", Dkc1NetShared() ? ", shared" : "");
    const char *names[kMainCount] = {
        [kMainContinue] = "Continue", [kMainOptions] = "Options", [kMainMods] = mods_label,
        [kMainOnline] = online_label, [kMainRa] = "RetroAchievements",
        [kMainReset] = s_menu.reset_armed ? "Reset Game? A again: yes" : "Reset Game",
        [kMainReload] = "Reload mods", [kMainFolder] = "Open mods folder",
        [kMainQuit] = "Quit"};
    int ids[kMainCount];
    const int n = MainItems(ids);
    for (int i = 0; i < n; i++) {
      const bool sel = s_menu.cursor[kPageMain] == i;
      DrawPointer(sel, tx, y);
      DrawText(names[ids[i]], tx + 10, y, sel ? kMenuHi : kMenuText, 1);
      y += 14;
    }
    WrapText("Esc/B: back   Enter/A: select", tx, y0 + panel_h - 26,
             max_width, 1, kMenuDim);
    WrapText(s_dirs[0], tx, y0 + panel_h - 14, max_width, 1, kMenuDim);
    return;
  }
#ifdef DKC1_HAVE_RCHEEVOS
  if (s_menu.page == kPageRa) {
    DrawRaPage();
    return;
  }
#endif
  if (s_menu.page == kPageOnline) {
    DrawOnlinePage();
    return;
  }
  if (s_menu.page == kPageMods) {
    DrawHeading("MODS", tx, y, 20, 2);
    y += 26;
    if (!s_list_count) {
      WrapText("No mods found. Copy a folder with main.lua (or a .lua "
               "file) into the mods folder and choose Reload mods.",
               tx, y, max_width, 6, kMenuText);
      return;
    }
    (void)rows;
    /* The description keeps three lines above the footer (a longer one
     * steps through its lines); the list gets the rest, as many rows as
     * fit, and scrolls with the cursor, with a bar when it is longer. */
    enum { kRowH = 11, kAboutLines = 3 };
    const int fy = y0 + panel_h - 20 - kAboutLines * kDkc1ModFontHeight;
    const int list_rows = (fy - 6 - y) / kRowH > 1 ? (fy - 6 - y) / kRowH : 1;
    const int cur = s_menu.cursor[kPageMods];
    const bool bar = s_list_count > list_rows;
    const int list_w = bar ? max_width - 8 : max_width;
    int first = cur - list_rows / 2;
    if (first > s_list_count - list_rows) first = s_list_count - list_rows;
    if (first < 0) first = 0;
    const int list_top = y;
    for (int i = first; i < s_list_count && i < first + list_rows; i++) {
      const Mod *m = &s_mods[i];
      const bool sel = cur == i;
      char label[160];
      snprintf(label, sizeof label, "%s%s", m->name,
               m->L && m->option_count ? " >" : "");
      const uint32_t color = m->errored ? kMenuErr : sel ? kMenuHi : kMenuText;
      DrawPointer(sel, tx, y);
      const int lx = DrawCheckbox(tx + 10, y, m->enabled, color);
      DrawMarquee(label, lx, y, tx + list_w - lx, color, sel, s_mods, i);
      y += kRowH;
    }
    if (bar) {
      const int track_h = list_rows * kRowH - 2;
      int thumb_h = track_h * list_rows / s_list_count;
      if (thumb_h < 6) thumb_h = 6;
      const int thumb_y = list_top + (track_h - thumb_h) * first /
                                     (s_list_count - list_rows);
      FillRect(tx + max_width - 3, list_top, 3, track_h, 0x80000000u);
      FillRect(tx + max_width - 3, thumb_y, 3, thumb_h, kMenuHi);
    }
    const Mod *m = &s_mods[cur];
    char info[400];
    snprintf(info, sizeof info, "%s%s%s%s%s", m->description,
             m->author[0] ? "  Author: " : "", m->author,
             m->version[0] ? "  v" : "", m->version);
    const char *about = m->errored ? m->error : info;
    FillRect(x0 + 4, fy - 4, panel_w - 8, 1, kMenuDim);
    WrapTextPaged(about, tx, fy, max_width, kAboutLines,
                  m->errored ? kMenuErr : kMenuDim, s_mods, cur);
    WrapText("A: toggle   >: options   B: back", tx,
             y0 + panel_h - 14, max_width, 1, kMenuDim);
    return;
  }
  Mod *m = &s_mods[s_menu.mod];
  DrawText(m->name, tx, y, kMenuHi, 1);
  y += 16;
  for (int i = 0; i < m->option_count; i++) {
    const Option *o = &m->options[i];
    const bool sel = s_menu.cursor[kPageOptions] == i;
    char label[128];
    int lx = tx + 10;
    const uint32_t color = sel ? kMenuHi : kMenuText;
    if (o->kind == kOptCheckbox) {
      lx = DrawCheckbox(lx, y, o->value != 0, color);
      snprintf(label, sizeof label, "%s", o->name);
    } else if (o->kind == kOptSlider)
      snprintf(label, sizeof label, "%s: < %d >", o->name, o->value);
    else
      snprintf(label, sizeof label, "%s", o->name);
    DrawPointer(sel, tx, y);
    DrawText(label, lx, y, color, 1);
    y += 12;
  }
  WrapText("A: toggle   </>: adjust   B: back", tx, y0 + panel_h - 14,
           max_width, 1, kMenuDim);
}

/* ------------------------------------------------------------------------ */
/* Overlay                                                                   */

static bool ConsoleVisible(void);
static void DrawConsole(void);

static bool GhostsVisible(void);
static void DrawGhosts(void);
static bool BindCanvas(void);

static bool OverlayNeeded(void) {
  if (s_menu.open || ConsoleVisible() || GhostsVisible()) return true;
#ifdef DKC1_HAVE_RCHEEVOS
  if (PopupNeeded()) return true;
#endif
  for (int i = 0; i < kMaxNotes; i++)
    if (s_notes[i].frames > 0) return true;
  for (int i = 0; i < s_mod_count; i++)
    if (s_mods[i].L && s_mods[i].hook_count[kHookHudRender]) return true;
  return false;
}

/* ---- Compact on-screen messages ------------------------------------------ */

/* A 3x5 capital font for the compact messages (lower case draws as capitals),
 * drawn for this project. Rows top to bottom, 4 is the left column. */
static const uint8_t kTinyFont[95][5] = {
  {0x0, 0x0, 0x0, 0x0, 0x0}, /*   */
  {0x2, 0x2, 0x2, 0x0, 0x2}, /* ! */
  {0x5, 0x5, 0x0, 0x0, 0x0}, /* " */
  {0x5, 0x7, 0x5, 0x7, 0x5}, /* # */
  {0x3, 0x6, 0x2, 0x3, 0x6}, /* $ */
  {0x5, 0x1, 0x2, 0x4, 0x5}, /* % */
  {0x2, 0x5, 0x2, 0x5, 0x3}, /* & */
  {0x2, 0x2, 0x0, 0x0, 0x0}, /* ' */
  {0x1, 0x2, 0x2, 0x2, 0x1}, /* ( */
  {0x4, 0x2, 0x2, 0x2, 0x4}, /* ) */
  {0x0, 0x5, 0x2, 0x5, 0x0}, /* star */
  {0x0, 0x2, 0x7, 0x2, 0x0}, /* + */
  {0x0, 0x0, 0x0, 0x2, 0x4}, /* , */
  {0x0, 0x0, 0x7, 0x0, 0x0}, /* - */
  {0x0, 0x0, 0x0, 0x0, 0x2}, /* . */
  {0x1, 0x1, 0x2, 0x4, 0x4}, /* slash */
  {0x7, 0x5, 0x5, 0x5, 0x7}, /* 0 */
  {0x2, 0x6, 0x2, 0x2, 0x7}, /* 1 */
  {0x7, 0x1, 0x7, 0x4, 0x7}, /* 2 */
  {0x7, 0x1, 0x3, 0x1, 0x7}, /* 3 */
  {0x5, 0x5, 0x7, 0x1, 0x1}, /* 4 */
  {0x7, 0x4, 0x7, 0x1, 0x7}, /* 5 */
  {0x7, 0x4, 0x7, 0x5, 0x7}, /* 6 */
  {0x7, 0x1, 0x2, 0x2, 0x2}, /* 7 */
  {0x7, 0x5, 0x7, 0x5, 0x7}, /* 8 */
  {0x7, 0x5, 0x7, 0x1, 0x7}, /* 9 */
  {0x0, 0x2, 0x0, 0x2, 0x0}, /* : */
  {0x0, 0x2, 0x0, 0x2, 0x4}, /* ; */
  {0x1, 0x2, 0x4, 0x2, 0x1}, /* < */
  {0x0, 0x7, 0x0, 0x7, 0x0}, /* = */
  {0x4, 0x2, 0x1, 0x2, 0x4}, /* > */
  {0x7, 0x1, 0x2, 0x0, 0x2}, /* ? */
  {0x2, 0x5, 0x7, 0x4, 0x3}, /* @ */
  {0x2, 0x5, 0x7, 0x5, 0x5}, /* A */
  {0x6, 0x5, 0x6, 0x5, 0x6}, /* B */
  {0x3, 0x4, 0x4, 0x4, 0x3}, /* C */
  {0x6, 0x5, 0x5, 0x5, 0x6}, /* D */
  {0x7, 0x4, 0x6, 0x4, 0x7}, /* E */
  {0x7, 0x4, 0x6, 0x4, 0x4}, /* F */
  {0x3, 0x4, 0x5, 0x5, 0x3}, /* G */
  {0x5, 0x5, 0x7, 0x5, 0x5}, /* H */
  {0x7, 0x2, 0x2, 0x2, 0x7}, /* I */
  {0x1, 0x1, 0x1, 0x5, 0x2}, /* J */
  {0x5, 0x5, 0x6, 0x5, 0x5}, /* K */
  {0x4, 0x4, 0x4, 0x4, 0x7}, /* L */
  {0x5, 0x7, 0x7, 0x5, 0x5}, /* M */
  {0x6, 0x5, 0x5, 0x5, 0x5}, /* N */
  {0x2, 0x5, 0x5, 0x5, 0x2}, /* O */
  {0x6, 0x5, 0x6, 0x4, 0x4}, /* P */
  {0x2, 0x5, 0x5, 0x7, 0x3}, /* Q */
  {0x6, 0x5, 0x6, 0x5, 0x5}, /* R */
  {0x3, 0x4, 0x2, 0x1, 0x6}, /* S */
  {0x7, 0x2, 0x2, 0x2, 0x2}, /* T */
  {0x5, 0x5, 0x5, 0x5, 0x7}, /* U */
  {0x5, 0x5, 0x5, 0x2, 0x2}, /* V */
  {0x5, 0x5, 0x7, 0x7, 0x5}, /* W */
  {0x5, 0x5, 0x2, 0x5, 0x5}, /* X */
  {0x5, 0x5, 0x2, 0x2, 0x2}, /* Y */
  {0x7, 0x1, 0x2, 0x4, 0x7}, /* Z */
  {0x6, 0x4, 0x4, 0x4, 0x6}, /* [ */
  {0x4, 0x4, 0x2, 0x1, 0x1}, /* backslash */
  {0x3, 0x1, 0x1, 0x1, 0x3}, /* ] */
  {0x2, 0x5, 0x0, 0x0, 0x0}, /* ^ */
  {0x0, 0x0, 0x0, 0x0, 0x7}, /* _ */
  {0x4, 0x2, 0x0, 0x0, 0x0}, /* ` */
  {0x2, 0x5, 0x7, 0x5, 0x5}, /* a */
  {0x6, 0x5, 0x6, 0x5, 0x6}, /* b */
  {0x3, 0x4, 0x4, 0x4, 0x3}, /* c */
  {0x6, 0x5, 0x5, 0x5, 0x6}, /* d */
  {0x7, 0x4, 0x6, 0x4, 0x7}, /* e */
  {0x7, 0x4, 0x6, 0x4, 0x4}, /* f */
  {0x3, 0x4, 0x5, 0x5, 0x3}, /* g */
  {0x5, 0x5, 0x7, 0x5, 0x5}, /* h */
  {0x7, 0x2, 0x2, 0x2, 0x7}, /* i */
  {0x1, 0x1, 0x1, 0x5, 0x2}, /* j */
  {0x5, 0x5, 0x6, 0x5, 0x5}, /* k */
  {0x4, 0x4, 0x4, 0x4, 0x7}, /* l */
  {0x5, 0x7, 0x7, 0x5, 0x5}, /* m */
  {0x6, 0x5, 0x5, 0x5, 0x5}, /* n */
  {0x2, 0x5, 0x5, 0x5, 0x2}, /* o */
  {0x6, 0x5, 0x6, 0x4, 0x4}, /* p */
  {0x2, 0x5, 0x5, 0x7, 0x3}, /* q */
  {0x6, 0x5, 0x6, 0x5, 0x5}, /* r */
  {0x3, 0x4, 0x2, 0x1, 0x6}, /* s */
  {0x7, 0x2, 0x2, 0x2, 0x2}, /* t */
  {0x5, 0x5, 0x5, 0x5, 0x7}, /* u */
  {0x5, 0x5, 0x5, 0x2, 0x2}, /* v */
  {0x5, 0x5, 0x7, 0x7, 0x5}, /* w */
  {0x5, 0x5, 0x2, 0x5, 0x5}, /* x */
  {0x5, 0x5, 0x2, 0x2, 0x2}, /* y */
  {0x7, 0x1, 0x2, 0x4, 0x7}, /* z */
  {0x3, 0x2, 0x6, 0x2, 0x3}, /* { */
  {0x2, 0x2, 0x2, 0x2, 0x2}, /* | */
  {0x6, 0x2, 0x3, 0x2, 0x6}, /* } */
  {0x0, 0x3, 0x6, 0x0, 0x0}, /* ~ */
};
enum { kTinyAdvance = 4, kTinyLine = 7 };

/* One line with a one-pixel dark outline; alpha in the colours' top byte
 * as everywhere (0 opaque). */
static void DrawTinyText(const char *text, int x, int y, uint32_t color, uint32_t outline) {
  for (int pass = 0; pass < 2; pass++) {
    int cx = x;
    for (const unsigned char *s = (const unsigned char *)text; *s && *s != '\n'; s++) {
      int c = *s;
      if (c < 32 || c > 126) c = '?';
      const uint8_t *g = kTinyFont[c - 32];
      for (int row = 0; row < 5; row++)
        for (int col = 0; col < 3; col++) {
          if (!(g[row] & (4 >> col))) continue;
          if (pass == 0) FillRect(cx + col - 1, y + row - 1, 3, 3, outline);
          else FillRect(cx + col, y + row, 1, 1, color);
        }
      cx += kTinyAdvance;
    }
  }
}

/* kDkc1Messages*: how DrawNotes shows messages. */
static int s_message_style;
void Dkc1ModsSetMessageStyle(int style) {
  s_message_style = style < 0 || style > 2 ? 0 : style;
}

/* Compact: small outlined capitals, no box, stacked up from the bottom-left
 * corner, newest at the bottom. */
static void DrawNotesCompact(void) {
  int n = 0;
  for (int i = 0; i < kMaxNotes; i++) n += s_notes[i].frames > 0 && s_notes[i].text[0];
  int y = s_canvas.h - 3 - n * kTinyLine + 1;
  for (int i = 0; i < kMaxNotes; i++) {
    if (s_notes[i].frames <= 0 || !s_notes[i].text[0]) continue;
    const uint32_t fade = s_notes[i].frames < 30
        ? (uint32_t)(255 - s_notes[i].frames * 255 / 30) : 0;
    const uint32_t shade = 0x60u + fade * (255u - 0x60u) / 255u;
    DrawTinyText(s_notes[i].text, 3, y, (fade << 24) | 0xffffffu, (shade << 24) | 0x101010u);
    y += kTinyLine;
  }
}

static void DrawNotes(void) {
  if (s_message_style == 2) return;
  if (s_message_style == 1) {
    DrawNotesCompact();
    return;
  }
  int y = 4;
  for (int i = 0; i < kMaxNotes; i++) {
    if (s_notes[i].frames <= 0 || !s_notes[i].text[0]) continue;
    const int tw = TextWidth(s_notes[i].text, 1);
    const int w = tw + 8 > s_canvas.w ? s_canvas.w : tw + 8;
    const int x = (s_canvas.w - w) / 2;
    const uint32_t fade = s_notes[i].frames < 30
        ? (uint32_t)(255 - s_notes[i].frames * 255 / 30) : 0;
    const uint32_t bg_alpha = 0x40u + fade * (255u - 0x40u) / 255u;
    FillRect(x, y, w, 14, (bg_alpha << 24) | 0x4a3220u);
    DrawText(s_notes[i].text, x + 4, y + 2, (fade << 24) | 0xffffffu, 1);
    y += 16;
  }
}

/* hud.footer(rows): keep a black strip under the picture for this frame.
 * True when this display can show it. */
static int L_Footer(lua_State *L) {
  lua_Integer h = luaL_checkinteger(L, 1);
  if (h < 0) h = 0;
  if (h > kFooterMax) h = kFooterMax;
  if (s_canvas.active && s_footer_ok && h > s_footer_h) {
    for (size_t i = (size_t)s_footer_h * s_canvas.w; i < (size_t)h * s_canvas.w; i++)
      s_footer_px[i] = 0xff000000u;
    s_footer_h = (int)h;
    s_footer_w = s_canvas.w;
  }
  lua_pushboolean(L, s_footer_ok);
  return 1;
}

int Dkc1ModsFooter(const uint32_t **pixels, int *width) {
  *pixels = s_footer_px;
  *width = s_footer_w;
  return s_footer_h;
}

void Dkc1ModsSetFooterSupported(bool supported) { s_footer_ok = supported; }

/* hud.sides(width [, color [, redraw]]): keep strips left and right of the
 * picture for this frame, `width` of 1080ths of the window height wide. With
 * redraw (the default) they start out filled with color; without it they
 * still show what was drawn last. Returns whether this display can show them
 * and whether they have to be drawn now. */
static int L_Sides(lua_State *L) {
  lua_Integer w = luaL_checkinteger(L, 1);
  const uint32_t color = CheckColor(L, 2, 0x000000) & 0xffffffu;
  bool redraw = lua_isnoneornil(L, 3) || lua_toboolean(L, 3);
  if (w < 0) w = 0;
  if (w > kSideMax) w = kSideMax;
  const bool ok = s_canvas.active && s_side_ok && !Dkc1ModMenuIsLauncher();
  if (ok && w > 0) {
    if (s_side_drawn_w != (int)w) redraw = true;
    s_side_w = s_side_drawn_w = (int)w;
    if (redraw) {
      s_side_color = color;
      s_side_serial++;
      for (int s = 0; s < 2; s++)
        for (size_t i = 0; i < (size_t)w * kSideHeight; i++) s_side_px[s][i] = 0xff000000u | color;
    }
  }
  lua_pushboolean(L, ok);
  lua_pushboolean(L, ok && w > 0 && redraw);
  return 2;
}

/* hud.target("left" | "right" | nil): hud.* draws on that strip, with x and y
 * from its corner, until it is called again or the hook ends. */
static void SetTarget(int target) {
  if (target) {
    s_canvas.px = (uint8_t *)s_side_px[target - 1];
    s_canvas.pitch = (size_t)s_side_w * 4;
    s_canvas.w = s_side_w;
    s_canvas.h = kSideHeight;
  } else if (s_target) {
    BindCanvas();
  }
  s_target = target;
}
static int L_Target(lua_State *L) {
  RequireCanvas(L);
  const char *name = luaL_optstring(L, 1, "");
  const int target = !strcmp(name, "left") ? 1 : !strcmp(name, "right") ? 2 : 0;
  if (target && !s_side_w) { lua_pushboolean(L, 0); return 1; }
  SetTarget(target);
  lua_pushboolean(L, 1);
  return 1;
}

int Dkc1ModsSides(const uint32_t *pixels[2], int *height, uint32_t *color, uint32_t *serial) {
  pixels[0] = s_side_px[0];
  pixels[1] = s_side_px[1];
  *height = kSideHeight;
  *color = s_side_color;
  *serial = s_side_serial;
  return s_side_w;
}
void Dkc1ModsSetSidesSupported(bool supported) { s_side_ok = supported; }

static void DrawEverything(bool advance_notes) {
  s_canvas.active = true;
  s_footer_h = 0;
  s_side_w = 0;
  DrawGhosts();
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    for (int h = 0; m->L && h < m->hook_count[kHookHudRender]; h++) {
      lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->hooks[kHookHudRender][h]);
      const bool ran = CallMod(m, 0, 0, kCallBudget);
      SetTarget(0);
      if (!ran) break;
    }
  }
  if (!s_menu.open) DrawNotes(); /* they show through the menu panel */
#ifdef DKC1_HAVE_RCHEEVOS
  /* Held while the menu is open; it would show through the panel. */
  if (!s_menu.open) DrawPopup(advance_notes);
#endif
  if (advance_notes)
    for (int i = 0; i < kMaxNotes; i++)
      if (s_notes[i].frames > 0) s_notes[i].frames--;
  if (ConsoleVisible()) DrawConsole();
  if (s_menu.open) DrawMenu();
  s_canvas.active = false;
}

static bool BindCanvas(void) {
  if (!g_ppu || !g_ppu->renderBuffer) return false;
  s_canvas.px = g_ppu->renderBuffer;
  s_canvas.pitch = (size_t)g_ppu->renderPitch;
  s_canvas.w = Dkc1VideoWidth();
  s_canvas.h = kFrameHeight;
  if (s_canvas.w > kMaxFrameWidth) s_canvas.w = kMaxFrameWidth;
  return s_canvas.w > 0;
}

void Dkc1ModsBotIdle(void) {
  if (!s_initialized) return;
  NetService(true);
  Fire(kHookUpdate, NULL, NULL);
}

void Dkc1ModsNewSession(void) {
  s_prev.valid = false;
  s_session.active = false;
}

void Dkc1ModsSendScreen(void) {
  if (s_initialized && BindCanvas())
    Dkc1ScreensFrame((const uint32_t *)s_canvas.px, s_canvas.pitch, s_canvas.w, &s_net_local,
                     Read16(0x088b), (uint16_t)(Read16(0x004a) - 2 - Read16(0x0895)));
}

void Dkc1ModsDrawOverlay(void) {
  s_clean_valid = false;
  s_sprite_count = 0;
  Dkc1ModsSendScreen();
  if (!s_initialized || !OverlayNeeded() || !BindCanvas()) { s_footer_h = s_side_w = 0; return; }
  for (int y = 0; y < s_canvas.h; y++)
    memcpy(s_clean + (size_t)y * s_canvas.w * 4,
           s_canvas.px + (size_t)y * s_canvas.pitch, (size_t)s_canvas.w * 4);
  s_clean_w = s_canvas.w;
  s_clean_h = s_canvas.h;
  s_clean_valid = true;
  DrawEverything(true);
}

void Dkc1ModsRedrawOverlay(void) {
  if (s_initialized) NetService(false); /* paused: keep the session alive */
  if (!s_initialized || !BindCanvas()) return;
  if (!s_clean_valid || s_clean_w != s_canvas.w) {
    /* First paused frame: the buffer still holds a clean game image. */
    Dkc1ModsDrawOverlay();
    return;
  }
  for (int y = 0; y < s_canvas.h; y++)
    memcpy(s_canvas.px + (size_t)y * s_canvas.pitch,
           s_clean + (size_t)y * s_canvas.w * 4, (size_t)s_canvas.w * 4);
  s_sprite_count = 0;
  DrawEverything(true);
}


/* ------------------------------------------------------------------------ */
/* Audio: sounds (decoded whole) and music (streamed OGG or whole WAV),     */
/* mixed into the host's game audio after the SNES APU and MSU-1.           */

typedef struct ModSound {
  int16_t *pcm; /* interleaved stereo */
  int frames, rate;
} ModSound;

typedef struct ModMusic {
  stb_vorbis *vorbis;     /* streamed OGG, or NULL for WAV */
  ModSound wav;           /* whole WAV */
  int rate;
  bool playing, loop;
  float volume;
  int16_t buf[4096 * 2];
  int buf_frames, buf_pos;
  double frac;
} ModMusic;

enum { kMaxVoices = 32, kMaxSoundSeconds = 60 };
static struct {
  bool active;
  Mod *mod;
  ModSound *sound;
  double pos, step;
  float left, right;
  uint32_t id;
} s_voices[kMaxVoices];
static uint32_t s_next_voice_id = 1;

static bool EndsWith(const char *s, const char *suffix) {
  size_t a = strlen(s), b = strlen(suffix);
  if (a < b) return false;
  for (size_t i = 0; i < b; i++)
    if (tolower((unsigned char)s[a - b + i]) != suffix[i]) return false;
  return true;
}

static uint32_t Le32(const uint8_t *p) {
  return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* PCM WAV (8/16-bit, mono/stereo) to interleaved stereo int16. */
static bool LoadWav(const char *path, ModSound *out, char *err, size_t errsz) {
  size_t size;
  uint8_t *data = (uint8_t *)ReadWholeFile(path, &size);
  if (!data) { snprintf(err, errsz, "cannot read file"); return false; }
  bool ok = false;
  if (size < 12 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4)) {
    snprintf(err, errsz, "not a RIFF/WAVE file");
    goto done;
  }
  int channels = 0, rate = 0, bits = 0, format = 0;
  const uint8_t *pcm = NULL;
  uint32_t pcm_size = 0;
  for (size_t off = 12; off + 8 <= size;) {
    const uint32_t len = Le32(data + off + 4);
    const uint8_t *body = data + off + 8;
    if (off + 8 + len > size) break;
    if (!memcmp(data + off, "fmt ", 4) && len >= 16) {
      format = body[0] | body[1] << 8;
      channels = body[2] | body[3] << 8;
      rate = (int)Le32(body + 4);
      bits = body[14] | body[15] << 8;
    } else if (!memcmp(data + off, "data", 4)) {
      pcm = body;
      pcm_size = len;
    }
    off += 8 + len + (len & 1);
  }
  if (format != 1 || (bits != 8 && bits != 16) || channels < 1 ||
      channels > 2 || rate < 4000 || rate > 192000 || !pcm) {
    snprintf(err, errsz, "only PCM 8/16-bit mono/stereo WAV is supported");
    goto done;
  }
  const int frame_bytes = channels * bits / 8;
  const int frames = (int)(pcm_size / (uint32_t)frame_bytes);
  if (frames > rate * kMaxSoundSeconds * 10) {
    snprintf(err, errsz, "file too long");
    goto done;
  }
  out->pcm = malloc((size_t)frames * 2 * sizeof(int16_t));
  out->frames = frames;
  out->rate = rate;
  for (int i = 0; i < frames; i++)
    for (int c = 0; c < 2; c++) {
      const int src = channels == 2 ? c : 0;
      const uint8_t *p = pcm + (size_t)i * frame_bytes + src * (bits / 8);
      out->pcm[i * 2 + c] = bits == 16 ? (int16_t)(p[0] | p[1] << 8)
                                       : (int16_t)((p[0] - 128) << 8);
    }
  ok = true;
done:
  free(data);
  return ok;
}

static bool LoadSoundFile(const char *path, ModSound *out, char *err,
                          size_t errsz) {
  memset(out, 0, sizeof *out);
  if (EndsWith(path, ".wav")) return LoadWav(path, out, err, errsz);
  if (!EndsWith(path, ".ogg")) {
    snprintf(err, errsz, "use .wav or .ogg");
    return false;
  }
  int channels = 0, rate = 0;
  short *pcm = NULL;
  const int frames = stb_vorbis_decode_filename(path, &channels, &rate, &pcm);
  if (frames <= 0 || !pcm) {
    snprintf(err, errsz, "cannot decode OGG");
    return false;
  }
  if (frames > rate * kMaxSoundSeconds) {
    free(pcm);
    snprintf(err, errsz, "sounds are limited to %d seconds; use audio.load_music",
             kMaxSoundSeconds);
    return false;
  }
  out->pcm = malloc((size_t)frames * 2 * sizeof(int16_t));
  out->frames = frames;
  out->rate = rate;
  for (int i = 0; i < frames; i++)
    for (int c = 0; c < 2; c++)
      out->pcm[i * 2 + c] = pcm[i * channels + (channels == 2 ? c : 0)];
  free(pcm);
  return true;
}

static void AudioReleaseMod(Mod *m) {
  for (int v = 0; v < kMaxVoices; v++)
    if (s_voices[v].mod == m) s_voices[v].active = false, s_voices[v].mod = NULL;
  for (int i = 0; i < m->sound_count; i++) {
    free(m->sounds[i]->pcm);
    free(m->sounds[i]);
  }
  m->sound_count = 0;
  for (int i = 0; i < m->music_count; i++) {
    ModMusic *mu = m->music[i];
    if (mu->vorbis) stb_vorbis_close(mu->vorbis);
    free(mu->wav.pcm);
    free(mu);
  }
  m->music_count = 0;
}

static void PanVolume(float volume, float pan, float *l, float *r) {
  if (pan < -1) pan = -1;
  if (pan > 1) pan = 1;
  *l = volume * (pan > 0 ? 1 - pan : 1);
  *r = volume * (pan < 0 ? 1 + pan : 1);
}

static int L_LoadSound(lua_State *L) {
  Mod *m = ModOf(L);
  const char *name = luaL_checkstring(L, 1);
  if (strstr(name, "..")) return luaL_error(L, "paths stay inside the mod folder");
  if (m->sound_count >= 64) return luaL_error(L, "too many sounds");
  char path[1400], err[160];
  snprintf(path, sizeof path, "%s/%s", m->dir, name);
  ModSound *snd = calloc(1, sizeof *snd);
  if (!LoadSoundFile(path, snd, err, sizeof err)) {
    free(snd);
    return luaL_error(L, "cannot load sound '%s': %s", name, err);
  }
  m->sounds[m->sound_count++] = snd;
  lua_pushinteger(L, m->sound_count);
  return 1;
}

static int L_PlaySound(lua_State *L) {
  Mod *m = ModOf(L);
  const lua_Integer h = luaL_checkinteger(L, 1);
  luaL_argcheck(L, h >= 1 && h <= m->sound_count, 1, "not a sound handle");
  const float volume = (float)luaL_optnumber(L, 2, 1.0);
  const float pan = (float)luaL_optnumber(L, 3, 0.0);
  const float pitch = (float)luaL_optnumber(L, 4, 1.0);
  luaL_argcheck(L, pitch > 0.05f && pitch < 8.0f, 4, "pitch 0.05..8");
  int slot = -1;
  for (int v = 0; v < kMaxVoices && slot < 0; v++)
    if (!s_voices[v].active) slot = v;
  if (slot < 0) slot = (int)(s_next_voice_id % kMaxVoices); /* steal */
  ModSound *snd = m->sounds[h - 1];
  s_voices[slot].active = true;
  s_voices[slot].mod = m;
  s_voices[slot].sound = snd;
  s_voices[slot].pos = 0;
  s_voices[slot].step = pitch; /* rate ratio applied at mix time */
  PanVolume(volume, pan, &s_voices[slot].left, &s_voices[slot].right);
  s_voices[slot].id = s_next_voice_id++;
  lua_pushinteger(L, s_voices[slot].id);
  return 1;
}

static int L_StopSound(lua_State *L) {
  const lua_Integer id = luaL_checkinteger(L, 1);
  for (int v = 0; v < kMaxVoices; v++)
    if (s_voices[v].active && s_voices[v].id == (uint32_t)id &&
        s_voices[v].mod == ModOf(L))
      s_voices[v].active = false;
  return 0;
}

static int L_LoadMusic(lua_State *L) {
  Mod *m = ModOf(L);
  const char *name = luaL_checkstring(L, 1);
  if (strstr(name, "..")) return luaL_error(L, "paths stay inside the mod folder");
  if (m->music_count >= 8) return luaL_error(L, "too many music tracks");
  char path[1400], err[160];
  snprintf(path, sizeof path, "%s/%s", m->dir, name);
  ModMusic *mu = calloc(1, sizeof *mu);
  mu->volume = 1.0f;
  if (EndsWith(path, ".ogg")) {
    int error = 0;
    mu->vorbis = stb_vorbis_open_filename(path, &error, NULL);
    if (!mu->vorbis) {
      free(mu);
      return luaL_error(L, "cannot open music '%s' (vorbis error %d)", name, error);
    }
    mu->rate = (int)stb_vorbis_get_info(mu->vorbis).sample_rate;
  } else if (EndsWith(path, ".wav")) {
    if (!LoadWav(path, &mu->wav, err, sizeof err)) {
      free(mu);
      return luaL_error(L, "cannot load music '%s': %s", name, err);
    }
    mu->rate = mu->wav.rate;
  } else {
    free(mu);
    return luaL_error(L, "music must be .ogg or .wav");
  }
  m->music[m->music_count++] = mu;
  lua_pushinteger(L, m->music_count);
  return 1;
}

static ModMusic *CheckMusic(lua_State *L, int idx) {
  Mod *m = ModOf(L);
  const lua_Integer h = luaL_checkinteger(L, idx);
  luaL_argcheck(L, h >= 1 && h <= m->music_count, idx, "not a music handle");
  return m->music[h - 1];
}

static void MusicRewind(ModMusic *mu) {
  if (mu->vorbis) stb_vorbis_seek_start(mu->vorbis);
  mu->buf_frames = mu->buf_pos = 0;
  mu->frac = 0;
}

static int L_PlayMusic(lua_State *L) {
  ModMusic *mu = CheckMusic(L, 1);
  mu->volume = (float)luaL_optnumber(L, 2, 1.0);
  mu->loop = lua_isnoneornil(L, 3) ? true : lua_toboolean(L, 3);
  MusicRewind(mu);
  mu->playing = true;
  return 0;
}
static int L_StopMusic(lua_State *L) { CheckMusic(L, 1)->playing = false; return 0; }
static int L_PauseMusic(lua_State *L) {
  ModMusic *mu = CheckMusic(L, 1);
  mu->playing = !lua_toboolean(L, 2) ? false : true;
  return 0;
}
static int L_MusicVolume(lua_State *L) {
  CheckMusic(L, 1)->volume = (float)luaL_checknumber(L, 2);
  return 0;
}
static int L_MusicPlaying(lua_State *L) {
  lua_pushboolean(L, CheckMusic(L, 1)->playing);
  return 1;
}
static int L_GameVolume(lua_State *L) {
  float v = (float)luaL_checknumber(L, 1);
  ModOf(L)->game_volume = v < 0 ? 0 : v > 1 ? 1 : v;
  return 0;
}

/* Next source frame of a music track (stereo), or false at its end. */
static bool MusicFrame(ModMusic *mu, int *l, int *r) {
  if (mu->vorbis) {
    if (mu->buf_pos >= mu->buf_frames) {
      mu->buf_frames = stb_vorbis_get_samples_short_interleaved(
          mu->vorbis, 2, mu->buf, (int)(sizeof mu->buf / sizeof *mu->buf));
      mu->buf_pos = 0;
      if (mu->buf_frames <= 0) return false;
    }
    *l = mu->buf[mu->buf_pos * 2];
    *r = mu->buf[mu->buf_pos * 2 + 1];
    mu->buf_pos++;
    return true;
  }
  if (mu->buf_pos >= mu->wav.frames) return false;
  *l = mu->wav.pcm[mu->buf_pos * 2];
  *r = mu->wav.pcm[mu->buf_pos * 2 + 1];
  mu->buf_pos++;
  return true;
}

static int16_t Clip16(int v) {
  return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

void Dkc1ModsMixAudio(int16_t *out, int frames, int channels, int rate) {
  if (!s_initialized || channels != 2 || frames <= 0) return;
  float game = 1.0f;
  bool any = false;
  for (int i = 0; i < s_mod_count; i++)
    if (s_mods[i].L) {
      any = true;
      if (s_mods[i].game_volume < game) game = s_mods[i].game_volume;
    }
  if (!any) return;
  if (game < 1.0f)
    for (int i = 0; i < frames * 2; i++) out[i] = (int16_t)(out[i] * game);
  for (int v = 0; v < kMaxVoices; v++) {
    if (!s_voices[v].active) continue;
    ModSound *snd = s_voices[v].sound;
    const double step = s_voices[v].step * snd->rate / rate;
    for (int i = 0; i < frames; i++) {
      const int idx = (int)s_voices[v].pos;
      if (idx + 1 >= snd->frames) { s_voices[v].active = false; break; }
      const float t = (float)(s_voices[v].pos - idx);
      const float sl = snd->pcm[idx * 2] * (1 - t) + snd->pcm[idx * 2 + 2] * t;
      const float sr = snd->pcm[idx * 2 + 1] * (1 - t) + snd->pcm[idx * 2 + 3] * t;
      out[i * 2] = Clip16(out[i * 2] + (int)(sl * s_voices[v].left));
      out[i * 2 + 1] = Clip16(out[i * 2 + 1] + (int)(sr * s_voices[v].right));
      s_voices[v].pos += step;
    }
  }
  for (int m = 0; m < s_mod_count; m++) {
    if (!s_mods[m].L) continue;
    for (int t = 0; t < s_mods[m].music_count; t++) {
      ModMusic *mu = s_mods[m].music[t];
      if (!mu->playing) continue;
      const double step = (double)mu->rate / rate;
      static int cur_l, cur_r;
      for (int i = 0; i < frames && mu->playing; i++) {
        mu->frac += step;
        while (mu->frac >= 1.0) {
          mu->frac -= 1.0;
          if (!MusicFrame(mu, &cur_l, &cur_r)) {
            if (mu->loop) {
              MusicRewind(mu);
              if (!MusicFrame(mu, &cur_l, &cur_r)) { mu->playing = false; break; }
            } else {
              mu->playing = false;
              break;
            }
          }
        }
        out[i * 2] = Clip16(out[i * 2] + (int)(cur_l * mu->volume));
        out[i * 2 + 1] = Clip16(out[i * 2 + 1] + (int)(cur_r * mu->volume));
      }
    }
  }
}

/* ------------------------------------------------------------------------ */
/* Keyboard and rumble (host supplied)                                      */

static uint8_t s_keys[512], s_keys_prev[512];

void Dkc1ModsSetKeyboard(const uint8_t *state, int count) {
  memcpy(s_keys_prev, s_keys, sizeof s_keys);
  memset(s_keys, 0, sizeof s_keys);
  if (state) memcpy(s_keys, state, (size_t)(count < 512 ? count : 512));
}

static bool s_triggers[2]; /* L2, R2 */
void Dkc1ModsSetTriggers(bool left, bool right) {
  s_triggers[0] = left;
  s_triggers[1] = right;
}
/* input.trigger("left" | "right"): L2 or R2 is held on a controller. The
 * console pad had no such buttons, so they are free for mods to use. */
static int L_Trigger(lua_State *L) {
  static const char *const kSides[] = {"left", "right", NULL};
  lua_pushboolean(L, s_triggers[luaL_checkoption(L, 1, NULL, kSides)]);
  return 1;
}

static int CheckKey(lua_State *L) {
  if (!s_config.key_scancode) return -1;
  const int code = s_config.key_scancode(luaL_checkstring(L, 1));
  if (code < 0 || code >= 512)
    luaL_error(L, "unknown key name '%s'", lua_tostring(L, 1));
  return code;
}
static int L_KeyDown(lua_State *L) {
  const int k = CheckKey(L);
  lua_pushboolean(L, k >= 0 && s_keys[k] && !ConsoleVisible() && !s_menu_open_flag());
  return 1;
}
static int L_KeyPressed(lua_State *L) {
  const int k = CheckKey(L);
  lua_pushboolean(L, k >= 0 && s_keys[k] && !s_keys_prev[k] &&
                         !ConsoleVisible() && !s_menu_open_flag());
  return 1;
}
static int L_Rumble(lua_State *L) {
  const float strength = (float)luaL_checknumber(L, 1);
  const int frames = (int)luaL_optinteger(L, 2, 10);
  if (s_config.rumble)
    s_config.rumble(strength < 0 ? 0 : strength > 1 ? 1 : strength,
                    frames * 1000 / 60);
  return 0;
}

/* ------------------------------------------------------------------------ */
/* Shared values between mods                                               */

enum { kMaxShared = 256 };
static struct {
  char key[64];
  int type; /* LUA_TNUMBER, LUA_TSTRING, LUA_TBOOLEAN */
  lua_Number number;
  lua_Integer integer;
  bool is_integer;
  char *string;
  bool boolean;
} s_shared[kMaxShared];
static int s_shared_count;

static int SharedFind(const char *key) {
  for (int i = 0; i < s_shared_count; i++)
    if (strcmp(s_shared[i].key, key) == 0) return i;
  return -1;
}

static int L_SharedSet(lua_State *L) {
  const char *key = luaL_checkstring(L, 1);
  luaL_argcheck(L, strlen(key) < 64, 1, "key up to 63 characters");
  const int type = lua_type(L, 2);
  int i = SharedFind(key);
  if (type == LUA_TNIL || type == LUA_TNONE) {
    if (i >= 0) {
      free(s_shared[i].string);
      s_shared[i] = s_shared[--s_shared_count];
    }
    return 0;
  }
  luaL_argcheck(L, type == LUA_TNUMBER || type == LUA_TSTRING ||
                   type == LUA_TBOOLEAN, 2, "number, string, boolean or nil");
  if (i < 0) {
    if (s_shared_count >= kMaxShared) return luaL_error(L, "shared table is full");
    i = s_shared_count++;
    memset(&s_shared[i], 0, sizeof s_shared[i]);
    CopyString(s_shared[i].key, sizeof s_shared[i].key, key);
  }
  free(s_shared[i].string);
  s_shared[i].string = NULL;
  s_shared[i].type = type;
  if (type == LUA_TNUMBER) {
    s_shared[i].is_integer = lua_isinteger(L, 2);
    s_shared[i].integer = lua_tointeger(L, 2);
    s_shared[i].number = lua_tonumber(L, 2);
  } else if (type == LUA_TSTRING) {
    s_shared[i].string = strdup(lua_tostring(L, 2));
  } else {
    s_shared[i].boolean = lua_toboolean(L, 2);
  }
  return 0;
}

static int L_SharedGet(lua_State *L) {
  const int i = SharedFind(luaL_checkstring(L, 1));
  if (i < 0) lua_pushnil(L);
  else if (s_shared[i].type == LUA_TNUMBER) {
    if (s_shared[i].is_integer) lua_pushinteger(L, s_shared[i].integer);
    else lua_pushnumber(L, s_shared[i].number);
  } else if (s_shared[i].type == LUA_TSTRING) lua_pushstring(L, s_shared[i].string);
  else lua_pushboolean(L, s_shared[i].boolean);
  return 1;
}

static int L_ModEnabled(lua_State *L) {
  const Mod *other = FindMod(luaL_checkstring(L, 1));
  lua_pushboolean(L, other && other->L);
  return 1;
}

/* ------------------------------------------------------------------------ */
/* More drawing                                                              */

static void DrawLine(int x0, int y0, int x1, int y1, uint32_t color) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
  int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  for (int guard = 0; guard < 8192; guard++) {
    BlendPixel(x0, y0, color);
    if (x0 == x1 && y0 == y1) break;
    const int e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

static int L_Line(lua_State *L) {
  RequireCanvas(L);
  DrawLine((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
           (int)luaL_checkinteger(L, 3), (int)luaL_checkinteger(L, 4),
           CheckColor(L, 5, 0xffffff));
  return 0;
}

static int L_Circle(lua_State *L) {
  RequireCanvas(L);
  const int cx = (int)luaL_checkinteger(L, 1), cy = (int)luaL_checkinteger(L, 2);
  const int r = (int)luaL_checkinteger(L, 3);
  const uint32_t color = CheckColor(L, 4, 0xffffff);
  const bool filled = lua_isnoneornil(L, 5) ? true : lua_toboolean(L, 5);
  luaL_argcheck(L, r >= 0 && r <= 512, 3, "radius 0..512");
  for (int y = -r; y <= r; y++)
    for (int x = -r; x <= r; x++) {
      const int d = x * x + y * y;
      if (d > r * r) continue;
      if (!filled && d < (r - 1) * (r - 1)) continue;
      BlendPixel(cx + x, cy + y, color);
    }
  return 0;
}

/* hud.image_part(id, sx, sy, sw, sh, x, y, scale, flip, alpha) */
static int L_ImagePart(lua_State *L) {
  RequireCanvas(L);
  const Image *img = CheckImage(L, 1);
  const int sx = (int)luaL_checkinteger(L, 2), sy = (int)luaL_checkinteger(L, 3);
  const int sw = (int)luaL_checkinteger(L, 4), sh = (int)luaL_checkinteger(L, 5);
  const int x = (int)luaL_checkinteger(L, 6), y = (int)luaL_checkinteger(L, 7);
  const int scale = (int)luaL_optinteger(L, 8, 1);
  const bool flip = lua_toboolean(L, 9);
  const int alpha = (int)luaL_optinteger(L, 10, 255);
  luaL_argcheck(L, scale >= 1 && scale <= 8, 8, "scale 1..8");
  for (int iy = 0; iy < sh; iy++)
    for (int ix = 0; ix < sw; ix++) {
      const int px = sx + (flip ? sw - 1 - ix : ix), py = sy + iy;
      if (px < 0 || py < 0 || px >= img->w || py >= img->h) continue;
      const uint32_t p = img->px[py * img->w + px];
      const uint32_t a = (p >> 24) * (uint32_t)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) / 255;
      if (!a) continue;
      FillRect(x + ix * scale, y + iy * scale, scale, scale,
               ((255u - a) << 24) | (p & 0xffffff));
    }
  return 0;
}

/* ------------------------------------------------------------------------ */
/* Command console (like sm64coopdx chat commands)                          */

enum { kConsoleLines = 64, kConsoleWidth = 160, kConsoleHistory = 16 };
static struct {
  bool open;
  char input[128];
  char log[kConsoleLines][kConsoleWidth];
  int log_head, log_count;
  char history[kConsoleHistory][128];
  int history_count, history_pos;
  /* "/ra login NAME" asks for the password on the input line: it is drawn
   * as asterisks, kept out of history and the log, and wiped after use. */
  bool secret;
  char secret_user[64];
} s_console;

static void ConsoleWipeInput(void) {
  volatile char *p = s_console.input;
  for (size_t i = 0; i < sizeof s_console.input; i++) p[i] = 0;
}

static bool ConsoleVisible(void) { return s_console.open; }

/* /lua runs code in a scratch state with the full mod API (and the mod
 * sandbox). "@id code" runs it inside that mod instead, to inspect it. */
static Mod s_console_mod;
static bool IsConsoleMod(const Mod *m) { return m == &s_console_mod; }

static void ConsoleLua(const char *code) {
  Mod *m = &s_console_mod;
  if (code[0] == '@') {
    char id[64];
    size_t n = strcspn(code + 1, " ");
    if (n >= sizeof id) n = sizeof id - 1;
    memcpy(id, code + 1, n);
    id[n] = 0;
    m = FindMod(id);
    if (!m || !m->L) {
      ConsoleLog("Mod '%s' is not enabled", id);
      return;
    }
    code += 1 + n;
    while (*code == ' ') code++;
  } else if (!m->L) {
    CopyString(m->id, sizeof m->id, "console");
    CopyString(m->name, sizeof m->name, "Consola");
    CopyString(m->dir, sizeof m->dir, s_config.user_dir ? s_config.user_dir : ".");
    if (!ModCreateState(m)) return;
  }
  if (!*code) {
    ConsoleLog("Usage: /lua <code>  or  /lua @mod <code>");
    return;
  }
  lua_State *L = m->L;
  const int top = lua_gettop(L);
  char *expr = malloc(strlen(code) + 8);
  sprintf(expr, "return %s", code);
  int rc = luaL_loadbufferx(L, expr, strlen(expr), "=consola", "t");
  free(expr);
  if (rc != LUA_OK) {
    lua_pop(L, 1);
    rc = luaL_loadbufferx(L, code, strlen(code), "=consola", "t");
  }
  if (rc != LUA_OK) {
    ConsoleLog("%s", lua_tostring(L, -1));
    lua_settop(L, top);
    return;
  }
  /* Not CallMod: a typo at the console must not stop the mod. */
  m->budget_ticks = 0;
  m->budget_limit = kLoadBudget;
  if (lua_pcall(L, 0, LUA_MULTRET, 0) != LUA_OK) {
    ConsoleLog("%s", lua_tostring(L, -1));
    lua_settop(L, top);
    return;
  }
  const int results = lua_gettop(L) - top;
  if (results > 0) {
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    for (int i = 1; i <= results; i++) {
      if (i > 1) luaL_addstring(&b, "  ");
      luaL_tolstring(L, top + i, NULL);
      luaL_addvalue(&b);
    }
    luaL_pushresult(&b);
    ConsoleLog("= %s", lua_tostring(L, -1));
  }
  lua_settop(L, top);
}

/* Auto reload: the newest modification time of a mod's files. */
static long long NewestTime(const char *path, int depth) {
  struct stat st;
  if (stat(path, &st) != 0) return 0;
  long long newest = (long long)st.st_mtime;
  if (!S_ISDIR(st.st_mode) || depth > 2) return newest;
  ModDir *dir = ModDirOpen(path);
  if (!dir) return newest;
  const char *entry;
  while ((entry = ModDirNext(dir)) != NULL) {
    if (entry[0] == '.') continue;
    char child[1400];
    snprintf(child, sizeof child, "%s/%s", path, entry);
    const long long t = NewestTime(child, depth + 1);
    if (t > newest) newest = t;
  }
  ModDirClose(dir);
  return newest;
}

static long long ModStamp(const Mod *m) {
  return NewestTime(m->single_file ? m->main : m->dir, 0);
}

static void WatchMods(void) {
  static int countdown;
  if (!s_config.watch_files || --countdown > 0) return;
  countdown = 60; /* about once a second */
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    if (!m->enabled || m->builtin) continue;
    const long long stamp = ModStamp(m);
    if (!m->stamp) { m->stamp = stamp; continue; }
    if (stamp == m->stamp) continue;
    m->stamp = stamp;
    fprintf(stderr, "[mods] %s changed on disk, reloading\n", m->id);
    if (ModLoad(m)) {
      for (int h = 0; m->L && h < m->hook_count[kHookModsLoaded]; h++) {
        lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->hooks[kHookModsLoaded][h]);
        CallMod(m, 0, 0, kCallBudget);
      }
      char note[160];
      snprintf(note, sizeof note, "Mod '%s' reloaded", m->name);
      Dkc1ModsNotify(note);
    }
  }
}
static bool s_menu_open_flag(void);

static void ConsoleLog(const char *fmt, ...) {
  char line[kConsoleWidth];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  for (char *t = line; *t; t++)
    if (*t == '\t') *t = ' ';
  /* Test hook: with DKC1_MODS_CONSOLE set, the log is echoed to stderr. */
  const char *echo = getenv("DKC1_MODS_CONSOLE");
  if (echo && *echo) fprintf(stderr, "[console] %s\n", line);
  /* One entry per text line. */
  for (char *p = line; p && *p;) {
    char *nl = strchr(p, '\n');
    if (nl) *nl = 0;
    CopyString(s_console.log[s_console.log_head], kConsoleWidth, p);
    s_console.log_head = (s_console.log_head + 1) % kConsoleLines;
    if (s_console.log_count < kConsoleLines) s_console.log_count++;
    p = nl ? nl + 1 : NULL;
  }
}

static int L_ChatCommand(lua_State *L) {
  Mod *m = ModOf(L);
  const char *name = luaL_checkstring(L, 1);
  const char *desc = luaL_optstring(L, 2, "");
  luaL_checktype(L, 3, LUA_TFUNCTION);
  if (m->command_count >= 16) return luaL_error(L, "too many commands");
  luaL_argcheck(L, *name && strlen(name) < 32 && !strchr(name, ' '), 1,
                "a single word up to 31 characters");
  lua_pushvalue(L, 3);
  const int i = m->command_count++;
  CopyString(m->commands[i].name, sizeof m->commands[i].name,
             name[0] == '/' ? name + 1 : name);
  CopyString(m->commands[i].description, sizeof m->commands[i].description, desc);
  m->commands[i].ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static void ConsoleRun(const char *line) {
  while (*line == ' ' || *line == '/') line++;
  if (!*line) return;
  char name[32];
  size_t n = strcspn(line, " ");
  if (n >= sizeof name) n = sizeof name - 1;
  memcpy(name, line, n);
  name[n] = 0;
  const char *args = line + strcspn(line, " ");
  while (*args == ' ') args++;
  ConsoleLog("> /%s%s%s", name, *args ? " " : "", args);
  if (strcmp(name, "ra") == 0) {
#ifdef DKC1_HAVE_RCHEEVOS
    if (strncmp(args, "login", 5) == 0 && (args[5] == ' ' || !args[5])) {
      const char *user = args + 5;
      while (*user == ' ') user++;
      if (!*user || strchr(user, ' ')) {
        ConsoleLog("Usage: /ra login NAME");
        return;
      }
      CopyString(s_console.secret_user, sizeof s_console.secret_user, user);
      s_console.secret = true;
      ConsoleLog("Password for %s (Enter to send, Esc to cancel):", user);
      return;
    }
    Dkc1AchievementsCommand(args);
#else
    ConsoleLog("This build has no RetroAchievements support");
#endif
    return;
  }
  if (strcmp(name, "help") == 0) {
    ConsoleLog("/help /mods /reload /clear /lua <code> /ra");
    for (int i = 0; i < s_mod_count; i++)
      for (int c = 0; s_mods[i].L && c < s_mods[i].command_count; c++)
        ConsoleLog("/%s  %s", s_mods[i].commands[c].name,
                   s_mods[i].commands[c].description);
    return;
  }
  if (strcmp(name, "mods") == 0) {
    for (int i = 0; i < s_mod_count; i++)
      ConsoleLog("[%c] %s (%s)%s", s_mods[i].L ? 'x' : ' ', s_mods[i].name,
                 s_mods[i].id, s_mods[i].errored ? " ERROR" : "");
    return;
  }
  if (strcmp(name, "reload") == 0) { Dkc1ModsReload(); return; }
  if (strcmp(name, "lua") == 0) { ConsoleLua(args); return; }
  if (strcmp(name, "clear") == 0) { s_console.log_count = 0; return; }
  for (int i = 0; i < s_mod_count; i++) {
    Mod *m = &s_mods[i];
    for (int c = 0; m->L && c < m->command_count; c++) {
      if (strcmp(m->commands[c].name, name) != 0) continue;
      lua_rawgeti(m->L, LUA_REGISTRYINDEX, m->commands[c].ref);
      lua_pushstring(m->L, args);
      if (CallMod(m, 1, 1, kCallBudget)) {
        const bool handled = lua_isnil(m->L, -1) || lua_toboolean(m->L, -1);
        lua_pop(m->L, 1);
        if (!handled) ConsoleLog("Usage: /%s %s", name, m->commands[c].description);
      }
      return;
    }
  }
  ConsoleLog("Unknown command: /%s  (try /help)", name);
}

bool Dkc1ModConsoleIsOpen(void) { return s_console.open; }
void Dkc1ModConsoleOpen(void) {
  if (!s_initialized) return;
  s_console.open = true;
  s_console.input[0] = 0;
  s_console.history_pos = s_console.history_count;
}
void Dkc1ModConsoleClose(void) {
  s_console.open = false;
  if (s_console.secret) {
    s_console.secret = false;
    ConsoleWipeInput();
  }
}

void Dkc1ModConsolePrint(const char *text) {
  if (s_initialized && text) ConsoleLog("%s", text);
}

void Dkc1ModConsoleText(const char *utf8) {
  if (!s_console.open || !utf8) return;
  const size_t n = strlen(s_console.input), add = strlen(utf8);
  if (n + add < sizeof s_console.input) memcpy(s_console.input + n, utf8, add + 1);
}

void Dkc1ModConsoleKey(int key) {
  if (!s_console.open) return;
  char *in = s_console.input;
  if (s_console.secret && key == kDkc1ConsoleEnter) {
    s_console.secret = false;
#ifdef DKC1_HAVE_RCHEEVOS
    Dkc1AchievementsLogin(s_console.secret_user, in);
#endif
    ConsoleWipeInput();
    return;
  }
  if (s_console.secret && key == kDkc1ConsoleEscape) {
    s_console.secret = false;
    ConsoleWipeInput();
    ConsoleLog("Login cancelled");
    return;
  }
  if (s_console.secret && (key == kDkc1ConsoleUp || key == kDkc1ConsoleDown))
    return;
  if (key == kDkc1ConsoleBackspace) {
    size_t n = strlen(in);
    while (n > 0 && (in[n - 1] & 0xc0) == 0x80) n--; /* UTF-8 continuation */
    if (n > 0) n--;
    in[n] = 0;
  } else if (key == kDkc1ConsoleEscape) {
    s_console.open = false;
  } else if (key == kDkc1ConsoleEnter) {
    if (in[0]) {
      if (s_console.history_count == kConsoleHistory) {
        memmove(s_console.history[0], s_console.history[1],
                sizeof s_console.history[0] * (kConsoleHistory - 1));
        s_console.history_count--;
      }
      CopyString(s_console.history[s_console.history_count++], 128, in);
      char line[128];
      CopyString(line, sizeof line, in);
      in[0] = 0;
      ConsoleRun(line);
    }
    s_console.history_pos = s_console.history_count;
  } else if (key == kDkc1ConsoleUp && s_console.history_pos > 0) {
    CopyString(in, 128, s_console.history[--s_console.history_pos]);
  } else if (key == kDkc1ConsoleDown) {
    if (s_console.history_pos < s_console.history_count - 1)
      CopyString(in, 128, s_console.history[++s_console.history_pos]);
    else { s_console.history_pos = s_console.history_count; in[0] = 0; }
  }
}

static void DrawConsole(void) {
  const int lines = 12;
  const int h = lines * kDkc1ModFontHeight + 18;
  const int y0 = s_canvas.h - h;
  FillRect(0, y0, s_canvas.w, h, 0x404a3220u);
  FillRect(0, y0, s_canvas.w, 1, kMenuHi);
  const int shown = s_console.log_count < lines ? s_console.log_count : lines;
  const int max_width = s_canvas.w - 8;
  for (int i = 0; i < shown; i++) {
    const int idx = (s_console.log_head - shown + i + kConsoleLines) % kConsoleLines;
    char line[kConsoleWidth];
    CopyString(line, sizeof line, s_console.log[idx]);
    line[FitText(line, max_width)] = 0;
    DrawText(line, 4, y0 + 3 + i * kDkc1ModFontHeight,
             line[0] == '>' ? kMenuHi : kMenuText, 1);
  }
  char prompt[160];
  const bool blink = (snes_frame_counter / 20) & 1;
  if (s_console.secret) {
    char stars[sizeof s_console.input];
    size_t n = 0;
    for (const char *p = s_console.input; *p && n + 1 < sizeof stars; p++)
      if ((*p & 0xc0) != 0x80) stars[n++] = '*';
    stars[n] = 0;
    snprintf(prompt, sizeof prompt, "Password: %s%s", stars, blink ? "_" : "");
  } else {
    snprintf(prompt, sizeof prompt, "/%s%s", s_console.input, blink ? "_" : "");
  }
  const char *shown_prompt = prompt;
  while (FitText(shown_prompt, max_width) < (int)strlen(shown_prompt)) {
    shown_prompt++;
    while ((*shown_prompt & 0xc0) == 0x80) shown_prompt++;
  }
  DrawText(shown_prompt, 4,
           s_canvas.h - kDkc1ModFontHeight - 3, 0xffffff, 1);
}

/* ------------------------------------------------------------------------ */
/* Incompatible tags                                                         */

static bool TagsOverlap(const char *a, const char *b) {
  char buf[128];
  CopyString(buf, sizeof buf, a);
  for (char *t = strtok(buf, " ,"); t; t = strtok(NULL, " ,")) {
    const size_t n = strlen(t);
    for (const char *p = b; *p;) {
      while (*p == ' ' || *p == ',') p++;
      const size_t m = strcspn(p, " ,");
      if (m == n && strncmp(p, t, n) == 0) return true;
      p += m;
    }
  }
  return false;
}

static bool IncompatibleWithEnabled(const Mod *m, char *other, size_t size) {
  if (!m->incompatible[0]) return false;
  for (int i = 0; i < s_mod_count; i++) {
    const Mod *o = &s_mods[i];
    if (o == m || !o->enabled || !o->incompatible[0]) continue;
    if (TagsOverlap(m->incompatible, o->incompatible)) {
      CopyString(other, size, o->name);
      return true;
    }
  }
  return false;
}

/* ------------------------------------------------------------------------ */

static void ConsoleShutdown(void) { ModUnload(&s_console_mod); }

static void RegisterExtraApi(lua_State *L) {
  static const luaL_Reg kAudio[] = {
    {"load_sound", L_LoadSound},   {"play", L_PlaySound},
    {"stop", L_StopSound},         {"load_music", L_LoadMusic},
    {"play_music", L_PlayMusic},   {"stop_music", L_StopMusic},
    {"resume_music", L_PauseMusic}, {"music_volume", L_MusicVolume},
    {"music_playing", L_MusicPlaying}, {"game_volume", L_GameVolume},
    {NULL, NULL}};
  SetFuncs(L, "audio", kAudio);
  lua_getglobal(L, "input");
  static const luaL_Reg kInputExtra[] = {
    {"trigger", L_Trigger}, {"key_down", L_KeyDown}, {"key_pressed", L_KeyPressed},
    {"rumble", L_Rumble}, {NULL, NULL}};
  luaL_setfuncs(L, kInputExtra, 0);
  lua_pop(L, 1);
  lua_getglobal(L, "hud");
  static const luaL_Reg kHudExtra[] = {
      {"footer", L_Footer},      {"sides", L_Sides}, {"target", L_Target},
      {"player_screen", L_PlayerScreen},
    {"line", L_Line}, {"circle", L_Circle}, {"image_part", L_ImagePart},
    {NULL, NULL}};
  luaL_setfuncs(L, kHudExtra, 0);
  lua_pop(L, 1);
  static const luaL_Reg kGlobals[] = {
    {"hook_chat_command", L_ChatCommand},
    {"shared_set", L_SharedSet},
    {"shared_get", L_SharedGet},
    {"mod_enabled", L_ModEnabled},
    {NULL, NULL}};
  SetFuncs(L, NULL, kGlobals);
}

#endif /* DKC1_HAVE_LUA */
