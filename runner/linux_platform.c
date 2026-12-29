/* Linux (and iOS and Android, built with DKC1_IOS / __ANDROID__) implementation of the SDL host's
 * platform UI contract.
 * Mac-prefixed entry points keep ABI compatibility with the shared SDL host,
 * as windows_platform.c does. There is no native menu bar or settings panel:
 * keyboard shortcuts and DKC1_* environment variables drive the host, and
 * preferences persist in linux.ini under the SDL preference directory. */
#include "verified_rom.h"
#include "macos_file_picker.h"
#include "macos_controls.h"
#include "macos_pause_menu.h"
#include "macos_metal_presenter.h"
#include <SDL.h>
#if defined(DKC1_IOS) || defined(__ANDROID__)
#define DKC1_MOBILE_PLATFORM 1
#include <dirent.h>
#endif
#ifdef DKC1_IOS
#include "ios/ios_file_picker.h"
#define MobilePickFile Dkc1IosPickFile
#define kMobileFolderHint "Files > On My iPhone > Banana Slamma"
#elif defined(__ANDROID__)
#include "android/android_bridge.h"
#define MobilePickFile Dkc1AndroidPickFile
#define kMobileFolderHint "the app's own storage"
#endif
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Preferences: flat "Section.key=value" lines -------------------------- */

typedef struct Entry { char key[96]; char value[4096]; } Entry;
static Entry s_entries[256];
static int s_entry_count, s_loaded;
static char s_config[4096];

static void ConfigPath(void) {
  if (s_config[0]) return;
  const char *override = getenv("DKC1_USER_DIR");
  char *path = override && *override ? SDL_strdup(override)
                                     : SDL_GetPrefPath("Flat2VR", "DKC1Recomp");
  snprintf(s_config, sizeof s_config, "%s/linux.ini", path ? path : ".");
  SDL_free(path);
}

static void Load(void) {
  if (s_loaded) return;
  s_loaded = 1;
  ConfigPath();
  FILE *f = fopen(s_config, "r");
  if (!f) return;
  char line[4200];
  while (s_entry_count < 256 && fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    char *eq = strchr(line, '=');
    if (!eq || eq == line) continue;
    *eq = 0;
    Entry *e = &s_entries[s_entry_count++];
    snprintf(e->key, sizeof e->key, "%s", line);
    snprintf(e->value, sizeof e->value, "%s", eq + 1);
  }
  fclose(f);
}

static void Save(void) {
  ConfigPath();
  char tmp[4200];
  snprintf(tmp, sizeof tmp, "%s.tmp", s_config);
  FILE *f = fopen(tmp, "w");
  if (!f) return;
  for (int i = 0; i < s_entry_count; i++)
    if (s_entries[i].value[0]) fprintf(f, "%s=%s\n", s_entries[i].key, s_entries[i].value);
  if (fclose(f) == 0) rename(tmp, s_config);
}

static Entry *Find(const char *section, const char *name) {
  Load();
  char key[96];
  snprintf(key, sizeof key, "%s.%s", section, name);
  for (int i = 0; i < s_entry_count; i++)
    if (!strcmp(s_entries[i].key, key)) return &s_entries[i];
  return NULL;
}

static void Write(const char *section, const char *name, const char *value) {
  Entry *e = Find(section, name);
  if (!e) {
    if (!value || s_entry_count >= 256) return;
    e = &s_entries[s_entry_count++];
    snprintf(e->key, sizeof e->key, "%s.%s", section, name);
  }
  snprintf(e->value, sizeof e->value, "%s", value ? value : "");
  Save();
}

static int ReadInt(const char *section, const char *name, int fallback) {
  Entry *e = Find(section, name);
  if (!e || !e->value[0]) return fallback;
  char *end;
  long v = strtol(e->value, &end, 10);
  return *end ? fallback : (int)v;
}

static void WriteInt(const char *section, const char *name, int value) {
  char text[32];
  snprintf(text, sizeof text, "%d", value);
  Write(section, name, text);
}

static char *ReadPath(const char *name) {
  Entry *e = Find("Paths", name);
  return e && e->value[0] ? strdup(e->value) : NULL;
}

static void WritePath(const char *name, const char *path) { Write("Paths", name, path); }

/* ---- Graphics and controls ------------------------------------------------ */

typedef struct Field { const char *name; size_t offset; } Field;
#define F(n) {#n, offsetof(Dkc1GraphicsSettings, n)}
static const Field fields[] = {
    F(display), F(upscaler), F(screen), F(reconstruct_mode), F(strength),
    F(softness), F(shading), F(crt.preset), F(crt.scanlines), F(crt.sharpness),
    F(crt.mask), F(crt.mask_strength), F(crt.glow), F(crt.halation),
    F(crt.curvature), F(window_scale), F(fullscreen), F(aspect), F(edge),
    F(audio_enabled), F(volume), F(state_slot), F(aquatic_fixes), F(launcher),
    F(partner_celebration_optin), F(graphics_api), F(music_volume), F(sfx_volume),
    F(messages), F(touch_controls), F(touch_opacity)};
#undef F

void Dkc1MacSaveGraphics(const Dkc1GraphicsSettings *s) {
  for (size_t i = 0; i < sizeof fields / sizeof *fields; i++)
    WriteInt("GraphicsV1", fields[i].name,
             *(const int *)((const char *)s + fields[i].offset));
}

void Dkc1MacLoadGraphics(Dkc1GraphicsSettings *s) {
  Dkc1GraphicsDefault(s);
  for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
    int *v = (int *)((char *)s + fields[i].offset);
    *v = ReadInt("GraphicsV1", fields[i].name, *v);
  }
  const char *v = getenv("DKC1_DISPLAY");
  if (v) Dkc1CrtDisplayFromName(v, &s->display);
  v = getenv("DKC1_CRT_PRESET");
  int preset;
  if (v && Dkc1CrtPresetFromName(v, &preset)) Dkc1CrtSettingsApplyPreset(&s->crt, preset);
  const char *names[] = {"nearest", "bilinear", "reconstruct", "sharp-bilinear"};
  if ((v = getenv("DKC1_UPSCALER")))
    for (int i = 0; i < 4; i++) if (!strcmp(v, names[i])) s->upscaler = i;
  const char *colors[] = {"raw", "crt", "composite", "trinitron"};
  if ((v = getenv("DKC1_SCREEN")))
    for (int i = 0; i < 4; i++) if (!strcmp(v, colors[i])) s->screen = i;
  const char *keys[] = {"DKC1_RECONSTRUCT_MODE", "DKC1_RECONSTRUCT_STRENGTH",
                        "DKC1_RECONSTRUCT_SOFTNESS", "DKC1_RECONSTRUCT_SHADING"};
  int *values[] = {&s->reconstruct_mode, &s->strength, &s->softness, &s->shading};
  for (int i = 0; i < 4; i++) if ((v = getenv(keys[i]))) *values[i] = atoi(v);
  Dkc1GraphicsClamp(s);
  /* The pixel-boundary, live-scroll and scroll-rebase fixes are on by
   * default in the shared adapter; this setting only opts into the
   * experimental wall extrapolation. */
  const char *flags[] = {"DKC1_WS_WALL_ADJACENCY", "DKC1_WS_WALL_SEAMS"};
  for (int i = 0; i < 2; i++) setenv(flags[i], s->aquatic_fixes ? "1" : "0", 0);
}

static void Defaults(Dkc1Controls *c) {
  memset(c, 0, sizeof *c);
  c->source[0] = 3;
  const int keys[] = {82, 81, 80, 79, 22, 29, 4, 27, 20, 26, 40, 229};
  const int pads[] = {12, 13, 14, 15, 2, 1, 4, 3, 10, 11, 7, 5};
  memcpy(c->keys[0], keys, sizeof keys);
  for (int p = 0; p < 2; p++) {
    c->deadzone[p] = 25;
    memcpy(c->pads[p], pads, sizeof pads);
  }
  c->assist_keys[0] = SDL_SCANCODE_BACKSPACE;
  c->assist_keys[1] = SDL_SCANCODE_TAB;
  c->assist_pads[0] = 109;
  c->assist_pads[1] = 111;
}

static void ControlsIo(Dkc1Controls *c, int save) {
  const char *names[] = {"source", "deadzone", "keys", "pads",
                         "assist_keys", "assist_pads", "assist_enabled"};
  int *arrays[] = {c->source, c->deadzone, &c->keys[0][0], &c->pads[0][0],
                   c->assist_keys, c->assist_pads, &c->assist_enabled};
  const int counts[] = {2, 2, 24, 24, 4, 4, 1};
  for (int group = 0; group < 7; group++)
    for (int i = 0; i < counts[group]; i++) {
      char key[80];
      snprintf(key, sizeof key, "%s%d", names[group], i);
      int *value = &arrays[group][i];
      if (save) {
        WriteInt("ControlsV1", key, *value);
        continue;
      }
      int v = ReadInt("ControlsV1", key, *value);
      int valid = group == 0 ? v >= 0 && v <= 3
                : group == 1 ? v >= 0 && v <= 100
                : group == 2 || group == 4 ? v >= 0 && v < SDL_NUM_SCANCODES
                : group == 6 ? v == 0 || v == 1
                : (v >= 0 && v <= 15) || (v >= 100 && v <= 111);
      if (valid) *value = v;
    }
}

void Dkc1MacSaveControls(const Dkc1Controls *c) { Dkc1Controls copy = *c; ControlsIo(&copy, 1); }
void Dkc1MacLoadControls(Dkc1Controls *c) { Defaults(c); ControlsIo(c, 0); }

#ifdef DKC1_MOBILE_PLATFORM
/* ---- iOS and Android: the ROM is a file in the app's own folder (the host
 * sets DKC1_USER_DIR to it). Any file there that verifies as the supported
 * ROM is used; otherwise the system document picker copies one in. ----- */

char *Dkc1MacChooseRom(void) {
  char error[192];
  size_t size;
  char *saved = ReadPath("DKC1");
  if (saved) {
    uint8_t *rom = Dkc1ReadVerifiedRom(saved, &size, error, sizeof error);
    if (rom) { free(rom); return saved; }
    free(saved);
    WritePath("DKC1", NULL);
  }
  const char *dir = getenv("DKC1_USER_DIR");
  DIR *d = dir ? opendir(dir) : NULL;
  struct dirent *entry;
  while (d && (entry = readdir(d))) {
    const char *name = entry->d_name;
    const size_t n = strlen(name);
    if (n < 5 || (SDL_strcasecmp(name + n - 4, ".sfc") && SDL_strcasecmp(name + n - 4, ".smc")))
      continue;
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    uint8_t *rom = Dkc1ReadVerifiedRom(path, &size, error, sizeof error);
    if (!rom) continue;
    free(rom);
    closedir(d);
    WritePath("DKC1", path);
    return strdup(path);
  }
  if (d) closedir(d);
  /* None there yet: the system document browser picks one (the picked file
   * is moved into Documents, so this happens once). */
  const char *message =
      "Choose your Donkey Kong Country (USA) v1.0 ROM (.sfc).\n\n"
      "It is copied into " kMobileFolderHint ", so you only do this once.";
  for (;;) {
    const SDL_MessageBoxButtonData buttons[] = {
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose ROM"},
      {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"},
    };
    const SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, NULL, "Banana Slamma",
                                    message, 2, buttons, NULL};
    int choice = 0;
    if (SDL_ShowMessageBox(&box, &choice) != 0 || choice != 1) return NULL;
    char *path = MobilePickFile(dir);
    if (!path) continue;
    uint8_t *rom = Dkc1ReadVerifiedRom(path, &size, error, sizeof error);
    if (rom) { free(rom); WritePath("DKC1", path); return path; }
    free(path);
    message = error;
  }
}
#else
/* ---- File dialogs via zenity or kdialog, when installed ------------------- */

static char *RunPicker(const char *command) {
  FILE *p = popen(command, "r");
  if (!p) return NULL;
  char path[4096] = {0};
  char *ok = fgets(path, sizeof path, p);
  int status = pclose(p);
  if (!ok || status != 0) return NULL;
  path[strcspn(path, "\r\n")] = 0;
  return path[0] ? strdup(path) : NULL;
}

static int HaveTool(const char *tool) {
  char command[128];
  snprintf(command, sizeof command, "command -v %s >/dev/null 2>&1", tool);
  return system(command) == 0;
}

static char *PickFile(const char *title, int directory) {
  char command[512];
  if (HaveTool("zenity")) {
    snprintf(command, sizeof command,
             "zenity --file-selection %s --title='%s' %s 2>/dev/null",
             directory ? "--directory" : "", title,
             directory ? "" : "--file-filter='SNES ROM | *.sfc *.smc' --file-filter='All files | *'");
    return RunPicker(command);
  }
  if (HaveTool("kdialog")) {
    snprintf(command, sizeof command, "kdialog --title '%s' %s 2>/dev/null", title,
             directory ? "--getexistingdirectory ." : "--getopenfilename . '*.sfc *.smc'");
    return RunPicker(command);
  }
  return NULL;
}

char *Dkc1MacChooseRom(void) {
  char error[192];
  size_t size;
  char *saved = ReadPath("DKC1");
  if (saved) {
    uint8_t *rom = Dkc1ReadVerifiedRom(saved, &size, error, sizeof error);
    if (rom) { free(rom); return saved; }
    free(saved);
    WritePath("DKC1", NULL);
  }
  if (!HaveTool("zenity") && !HaveTool("kdialog")) {
    const char *message =
        "Pass the ROM path on the command line:\n\n"
        "  dkc1_linux \"/path/to/Donkey Kong Country (USA).sfc\"\n\n"
        "or install zenity or kdialog for a file picker.";
    fprintf(stderr, "%s\n", message);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "DKC1Recomp", message, NULL);
    return NULL;
  }
  for (;;) {
    char *path = PickFile("Choose your DKC1 USA v1.0 ROM", 0);
    if (!path) return NULL;
    uint8_t *rom = Dkc1ReadVerifiedRom(path, &size, error, sizeof error);
    if (rom) { free(rom); WritePath("DKC1", path); return path; }
    free(path);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Unsupported ROM", error, NULL);
  }
}
#endif /* DKC1_MOBILE_PLATFORM */

char *Dkc1MacSavedBabyKongRom(void) { return ReadPath("DKC3"); }
void Dkc1MacSetBabyKongRom(const char *p) { WritePath("DKC3", p); }
int Dkc1MacSavedBabyKongEnabled(void) { return ReadInt("Mods", "BabyKong", 0); }
void Dkc1MacSetBabyKongEnabled(int enabled) { WriteInt("Mods", "BabyKong", enabled != 0); }
char *Dkc1MacSavedMsu1(void) { return ReadPath("MSU1"); }
void Dkc1MacClearMsu1(void) { WritePath("MSU1", NULL); }
char *Dkc1MacChooseMsu1(void) {
#ifdef DKC1_MOBILE_PLATFORM
  return NULL; /* no folder picker on iOS yet */
#else
  /* Extracted folders only; .msu1/.zip archives need the Windows extractor. */
  char *out = PickFile("Choose extracted MSU-1 folder containing track-N.pcm", 1);
  if (out) WritePath("MSU1", out);
  return out;
#endif
}

Dkc1MacFullscreenScaling Dkc1MacSavedFullscreenScaling(void) {
  return (Dkc1MacFullscreenScaling)ReadInt("Host", "Scaling", kDkc1MacFullscreenSharpBilinear);
}
void Dkc1MacSetFullscreenScaling(Dkc1MacFullscreenScaling v) { WriteInt("Host", "Scaling", v); }
/* Linux has no menu to pick a level-edge policy, so the stored value was only
 * ever the old glide default. Always shift: near a level wall the wide view
 * slides inward so it never shows past the wall, with no black bars at a
 * level's start, end or in a boss lair. Its terrain and parallax planes are
 * pinned to their real scroll, so nothing drifts. DKC1_WIDESCREEN_EDGE still
 * overrides it for a run (e.g. bars). */
Dkc1EdgePolicy Dkc1MacSavedWidescreenEdge(void) {
  return kDkc1EdgeShift;
}
void Dkc1MacSetWidescreenEdge(Dkc1EdgePolicy v) { WriteInt("GraphicsV1", "edge", v); }

/* ---- No native menus or settings panel on Linux --------------------------- */

void Dkc1MacInstallMenu(void) {}
void Dkc1MacUpdateGraphicsMenuState(int display, int upscaler, int screen) {
  (void)display; (void)upscaler; (void)screen;
}
void Dkc1MacUpdateMenuState(int paused, int fullscreen, Dkc1MacFullscreenScaling scaling,
                            Dkc1VideoAspect aspect, Dkc1EdgePolicy edge,
                            unsigned char layer_mask, int provenance,
                            int replacement_music, int baby_kong_enabled,
                            int baby_kong_ready, int dixie_enabled) {
  (void)paused; (void)fullscreen; (void)scaling; (void)aspect; (void)edge;
  (void)layer_mask; (void)provenance; (void)replacement_music;
  (void)baby_kong_enabled; (void)baby_kong_ready; (void)dixie_enabled;
}
int Dkc1MacPauseMenuIsOpen(void) { return 0; }
int Dkc1MacShowPauseMenu(void *window, Dkc1GraphicsSettings *graphics,
                         Dkc1Controls *controls, int page) {
  (void)window; (void)graphics; (void)controls; (void)page;
  return 0; /* Keeps the previous pause state; settings live in linux.ini. */
}
int Dkc1MacEditControls(Dkc1Controls *controls) { (void)controls; return 0; }

/* ---- Mac display-link and Metal entry points are not selected on Linux --- */

int Dkc1MacDisplayLinkStart(void *w, double fps) { (void)w; (void)fps; return 0; }
int Dkc1MacDisplayLinkWait(unsigned long long a, double b, double *c, double *d,
                           double *e, unsigned long long *f) {
  (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
  return 0;
}
void Dkc1MacDisplayLinkStop(void) {}
int Dkc1MacMetalPresenterStart(void *w, double hz, Dkc1MacFullscreenScaling s, int f) {
  (void)w; (void)hz; (void)s; (void)f;
  return 0;
}
void Dkc1MacMetalPresenterQueueFrame(const uint32_t *p, int w, int h, int width,
                                     const Dkc1MacPresentationFrameInfo *i) {
  (void)p; (void)w; (void)h; (void)width; (void)i;
}
void Dkc1MacMetalPresenterSetGeometry(int w, int f) { (void)w; (void)f; }
void Dkc1MacMetalPresenterSetScaling(Dkc1MacFullscreenScaling s) { (void)s; }
void Dkc1MacMetalPresenterSetActive(int a) { (void)a; }
void Dkc1MacMetalPresenterFlush(void) {}
void Dkc1MacMetalPresenterStop(void) {}
void Dkc1MacMetalPresenterSetGraphics(const Dkc1GraphicsSettings *s) { (void)s; }
