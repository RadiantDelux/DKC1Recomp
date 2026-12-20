#ifndef DKC1_ACHIEVEMENTS_H
#define DKC1_ACHIEVEMENTS_H

/* RetroAchievements for the desktop hosts (docs/RETROACHIEVEMENTS.md).
 *
 * The module only reads WRAM and SRAM after each emulated frame: it never
 * changes guest state. It runs in softcore mode. Login uses the mod console
 * (/ra login NAME); only the session token is stored, never the password.
 * Without DKC1_HAVE_RCHEEVOS every call is an empty inline stub. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DKC1_RA_BADGE_SIZE 24 /* game pixels */
#define DKC1_RA_BADGE_FULL 64 /* source pixels kept for window-res drawing */

enum {
  kDkc1RaDisabled = -1,
  kDkc1RaLoggedOut = 0,
  kDkc1RaLoggingIn = 1,
  kDkc1RaLoggedIn = 2,
};

typedef struct {
  int login; /* kDkc1Ra* */
  bool game_loaded, waiting_for_mods;
  char user[64], game[128], error[160];
  uint32_t score, unlocked, total, points_unlocked, points_total;
} Dkc1RaStatus;

/* One line of the achievement list: a bucket header or an achievement. */
typedef struct {
  bool header, unlocked;
  char title[96], description[192], progress[24];
  char badge[24]; /* key for Dkc1AchievementsBadge */
  uint32_t points;
} Dkc1RaRow;

typedef struct {
  char title[96], description[192], badge[24];
  uint32_t points;
} Dkc1RaPopup;

#ifdef DKC1_HAVE_RCHEEVOS
/* Hashes the verified cartridge image. Call it before any in-memory patch
 * (MSU-1 music mute), since RetroAchievements identifies the stock ROM. */
void Dkc1AchievementsHashRom(const uint8_t *rom, size_t rom_size);
/* Starts the client and logs in with the stored session, if any. */
void Dkc1AchievementsInit(const char *user_dir);
void Dkc1AchievementsShutdown(void);
/* After every emulated frame. */
void Dkc1AchievementsFrame(void);
/* Once per host loop iteration while no frame runs (pause, menus). */
void Dkc1AchievementsIdle(void);
/* After loading a save state or rewinding: re-arms every trigger. */
void Dkc1AchievementsStateLoaded(void);
/* Console command arguments after "/ra". */
void Dkc1AchievementsCommand(const char *args);
/* Starts a password login. The password is not kept after the call. */
void Dkc1AchievementsLogin(const char *user, const char *password);
void Dkc1AchievementsLogout(void);
/* Menu and overlay data; all main thread. */
void Dkc1AchievementsGetStatus(Dkc1RaStatus *status);
int Dkc1AchievementsList(Dkc1RaRow *rows, int max_rows);
bool Dkc1AchievementsHasPopup(void);
bool Dkc1AchievementsTakePopup(Dkc1RaPopup *popup);
/* DKC1_RA_BADGE_SIZE squared 0xAARRGGBB pixels, or NULL until loaded. */
const uint32_t *Dkc1AchievementsBadge(const char *key);
/* The same badge at source resolution (at most DKC1_RA_BADGE_FULL square). */
const uint32_t *Dkc1AchievementsBadgeFull(const char *key, int *w, int *h);
#else
static inline void Dkc1AchievementsHashRom(const uint8_t *r, size_t n) {
  (void)r; (void)n;
}
static inline void Dkc1AchievementsInit(const char *u) { (void)u; }
static inline void Dkc1AchievementsShutdown(void) {}
static inline void Dkc1AchievementsFrame(void) {}
static inline void Dkc1AchievementsIdle(void) {}
static inline void Dkc1AchievementsStateLoaded(void) {}
#endif

#endif
