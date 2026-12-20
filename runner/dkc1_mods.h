#pragma once
/* Lua mod system: discovery, per-mod sandboxed Lua states, game hooks, HUD
 * drawing, per-mod storage and the in-game mods menu. See docs/LUA_MODS.md.
 *
 * Hosts call, in order, every emulated frame:
 *   Dkc1ModsBeforeFrame(&input)   before RtlRunFrame (mods may edit input)
 *   Dkc1ModsAfterFrame()          after RtlRunFrame (update + game events)
 * and once per presented frame, after the PPU drew it:
 *   Dkc1ModsDrawOverlay()         HUD hooks, notifications, the mods menu
 * Without Lua (DKC1_HAVE_LUA undefined) every entry point is a no-op. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  kDkc1ModMenuUp,
  kDkc1ModMenuDown,
  kDkc1ModMenuLeft,
  kDkc1ModMenuRight,
  kDkc1ModMenuAccept,
  kDkc1ModMenuBack,
  kDkc1ModMenuErase, /* Backspace while a menu text field is being edited */
};

/* An image the presenter draws over the frame at window resolution, given
 * in frame pixels. Pixels are straight-alpha 0xAARRGGBB, stable until the
 * next overlay draw. */
typedef struct {
  const uint32_t *px;
  int w, h;          /* source size */
  int x, y, size;    /* square destination in frame pixels */
  int clip_y0, clip_y1; /* visible rows in frame pixels */
} Dkc1OverlaySprite;

/* Editing keys for the mod command console (text arrives separately). */
enum {
  kDkc1ConsoleEnter,
  kDkc1ConsoleBackspace,
  kDkc1ConsoleEscape,
  kDkc1ConsoleUp,
  kDkc1ConsoleDown,
};

typedef struct Dkc1ModsConfig {
  /* Folders scanned for mods, highest priority first (a mod id found in an
   * earlier folder hides the same id in later ones). */
  const char *mod_dirs[4];
  int mod_dir_count;
  /* Where the enabled list (mods_enabled.txt) and mod_storage/ live; NULL
   * keeps everything in memory (headless runs). */
  const char *user_dir;
  /* Comma-separated mod ids to enable instead of the saved list. */
  const char *enable_override;
  const uint8_t *rom;
  size_t rom_size;
  /* Optional: opens the user mods folder in the desktop file manager. */
  void (*open_folder)(const char *path);
  /* Optional: keyboard key name ("F", "Space", "Left Shift"...) to the
   * index used by Dkc1ModsSetKeyboard, or -1. */
  int (*key_scancode)(const char *name);
  /* Optional: controller rumble, strength 0..1. */
  void (*rumble)(float strength, int milliseconds);
  /* Reload an enabled mod by itself when its files change on disk. */
  bool watch_files;
} Dkc1ModsConfig;

#ifdef DKC1_HAVE_LUA
void Dkc1ModsInit(const Dkc1ModsConfig *config);
void Dkc1ModsShutdown(void);
void Dkc1ModsReload(void);
void Dkc1ModsBeforeFrame(uint32_t *input);
void Dkc1ModsAfterFrame(void);
/* Saves the clean frame and draws mod HUDs, notifications and the menu. */
void Dkc1ModsDrawOverlay(void);
/* Redraws the overlay over the last clean frame (menu open, game paused). */
void Dkc1ModsRedrawOverlay(void);
void Dkc1ModsOnStateLoaded(void);
/* Quick-save sidecar for mod data: write after saving a state, read after
 * loading one (a missing file behaves like Dkc1ModsOnStateLoaded). */
bool Dkc1ModsSaveState(const char *path);
void Dkc1ModsLoadState(const char *path);
void Dkc1ModsNotify(const char *text);
bool Dkc1ModMenuIsOpen(void);
void Dkc1ModMenuOpen(void);
void Dkc1ModMenuClose(void);
void Dkc1ModMenuInput(int action);
/* True while a menu text field (RetroAchievements login) takes typing. */
bool Dkc1ModMenuWantsText(void);
/* With true, overlay icons that have a source-resolution image are left out
 * of the frame and listed for the presenter instead. */
void Dkc1ModsSetHiresSprites(bool enabled);
int Dkc1ModsOverlaySprites(const Dkc1OverlaySprite **sprites);
/* Opens the overlay menu straight on the RetroAchievements page. */
void Dkc1ModMenuOpenRetroAchievements(void);
void Dkc1ModMenuText(const char *utf8);
int Dkc1ModsEnabledCount(void);
/* Adds mod sounds and music into interleaved stereo game audio. */
void Dkc1ModsMixAudio(int16_t *samples, int frames, int channels, int rate);
/* Keyboard state for this frame, indexed like key_scancode. */
void Dkc1ModsSetKeyboard(const uint8_t *state, int count);
bool Dkc1ModConsoleIsOpen(void);
void Dkc1ModConsoleOpen(void);
void Dkc1ModConsoleClose(void);
void Dkc1ModConsoleText(const char *utf8);
void Dkc1ModConsoleKey(int key);
/* Adds a line to the console log (RetroAchievements messages). */
void Dkc1ModConsolePrint(const char *text);
/* Count of mod writes to game memory; it only grows. */
uint32_t Dkc1ModsGameWriteCount(void);
#else
static inline void Dkc1ModsInit(const Dkc1ModsConfig *c) { (void)c; }
static inline void Dkc1ModsShutdown(void) {}
static inline void Dkc1ModsReload(void) {}
static inline void Dkc1ModsBeforeFrame(uint32_t *i) { (void)i; }
static inline void Dkc1ModsAfterFrame(void) {}
static inline void Dkc1ModsDrawOverlay(void) {}
static inline void Dkc1ModsRedrawOverlay(void) {}
static inline void Dkc1ModsOnStateLoaded(void) {}
static inline bool Dkc1ModsSaveState(const char *p) { (void)p; return false; }
static inline void Dkc1ModsLoadState(const char *p) { (void)p; }
static inline void Dkc1ModsNotify(const char *t) { (void)t; }
static inline bool Dkc1ModMenuIsOpen(void) { return false; }
static inline void Dkc1ModMenuOpen(void) {}
static inline void Dkc1ModMenuClose(void) {}
static inline void Dkc1ModMenuInput(int a) { (void)a; }
static inline bool Dkc1ModMenuWantsText(void) { return false; }
static inline void Dkc1ModsSetHiresSprites(bool e) { (void)e; }
static inline int Dkc1ModsOverlaySprites(const Dkc1OverlaySprite **s) {
  *s = NULL;
  return 0;
}
static inline void Dkc1ModMenuOpenRetroAchievements(void) {}
static inline void Dkc1ModMenuText(const char *t) { (void)t; }
static inline int Dkc1ModsEnabledCount(void) { return 0; }
static inline void Dkc1ModsMixAudio(int16_t *s, int f, int c, int r) {
  (void)s; (void)f; (void)c; (void)r;
}
static inline void Dkc1ModsSetKeyboard(const uint8_t *s, int c) { (void)s; (void)c; }
static inline bool Dkc1ModConsoleIsOpen(void) { return false; }
static inline void Dkc1ModConsoleOpen(void) {}
static inline void Dkc1ModConsoleClose(void) {}
static inline void Dkc1ModConsolePrint(const char *t) { (void)t; }
static inline uint32_t Dkc1ModsGameWriteCount(void) { return 0; }
static inline void Dkc1ModConsoleText(const char *t) { (void)t; }
static inline void Dkc1ModConsoleKey(int k) { (void)k; }
#endif
