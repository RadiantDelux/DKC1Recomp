#pragma once
/* Player screens: a small picture of every online player's game.
 *
 * No video is sent. Each game describes what it shows (where the view is, the
 * pose, palette and place of each actor in it) about 10-15 times a second,
 * plus small compressed blocks of the background the first time they come
 * into view. The receiver keeps the blocks and draws the actors from its own
 * ROM, like the online ghosts. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dkc1_net.h"

enum { kDkc1ScreenWidth = 128, kDkc1ScreenHeight = 112 }; /* half the SNES's */

/* A mod shows the screens. Everybody in the session sends as long as anyone
 * watches. */
void Dkc1ScreensSetViewing(bool viewing);
bool Dkc1ScreensViewing(void);

/* After a game frame was drawn and before anything is drawn over it. world_y0
 * is the world height shown on the top line. */
void Dkc1ScreensFrame(const uint32_t *pixels, size_t pitch, int width,
                      const Dkc1NetPlayerState *local, int camera_x, int world_y0);

/* For a game that is not shown (dkc1_bots.c): whether the next frame has to
 * be drawn for its screen, and what to call for one that was not. */
bool Dkc1ScreensDue(void);
void Dkc1ScreensSkipped(void);

/* A screen packet's payload, from player id. */
void Dkc1ScreensReceive(int id, const uint8_t *data, size_t len);

typedef struct Dkc1ScreenInfo {
  int age; /* frames since the last packet */
  int lives;
  bool in_level;
} Dkc1ScreenInfo;
bool Dkc1ScreensInfo(int id, Dkc1ScreenInfo *info);

/* The player's screen as XRGB8888, kDkc1ScreenWidth wide; NULL without one. */
const uint32_t *Dkc1ScreensPicture(int id, const Dkc1NetPlayerState *state);
