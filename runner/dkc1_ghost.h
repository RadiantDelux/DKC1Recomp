#pragma once
/* Draws a Kong pose straight from the supported DKC1 ROM, for the online
 * ghosts. The game keeps one pointer per pose at $BB:CC9C (indexed by the
 * actor's $0D11 value); each frame is the Rare sprite format the Baby Kong
 * decoder reads. Nothing is copied out of the ROM onto disk. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void Dkc1GhostSetRom(const uint8_t *rom, size_t size);
void Dkc1GhostFree(void);
/* The game's giant banana (sprite $74) recoloured gold, as a sheet of 16
 * turning frames of kDkc1GoldenBananaFrame square, 8 per row, ARGB
 * (alpha 255 = opaque). malloc'd; false without the ROM. */
enum { kDkc1GoldenBananaFrame = 48 };
bool Dkc1GoldenBananaSheet(uint32_t **px, int *w, int *h);

/* Pixel bounds of a pose relative to the actor position (feet at y = 0). */
bool Dkc1GhostBounds(uint16_t pose, int *x0, int *y0, int *x1, int *y1);

/* Draws onto an XRGB8888 buffer. (x, y) is the actor position on screen;
 * alpha 0..255. palette is a palette pointer in bank $BC, as the game keeps
 * them at $1AD3; 0 uses the leading Kong's own (kong 1 Donkey, 2 Diddy). */
void Dkc1GhostDraw(uint8_t *pixels, size_t pitch, int width, int height,
                   int x, int y, uint16_t pose, bool facing_left, int kong,
                   uint16_t palette, int alpha);

/* Character skins, for ghosts of players who wear one. A mod folder may hold
 * ghosts.bin with its skins' pictures (tools/build_ghost_skins.py writes it);
 * it is read whether or not the mod is enabled, so everyone who has the mod
 * sees the skins. Returns how many skins the file added. */
int Dkc1GhostSkinsLoad(const char *path);
void Dkc1GhostSkinsFree(void);
bool Dkc1GhostSkinBounds(const char *skin, uint16_t frame, int *x0, int *y0,
                         int *x1, int *y1);
/* False when we do not have that skin or picture. The colours are dimmed the
 * way `palette` is dimmer than the Kong's daylight palette. */
bool Dkc1GhostSkinDraw(uint8_t *pixels, size_t pitch, int width, int height,
                       int x, int y, const char *skin, uint16_t frame,
                       bool facing_left, int kong, uint16_t palette, int alpha);

/* The same art at half size, for the player screens (dkc1_screens.h): onto a
 * packed XRGB8888 picture; (x, y) is still in SNES pixels. The pose version
 * draws any actor, with a palette pointer in bank $BC. */
void Dkc1GhostDrawHalf(uint32_t *pixels, int width, int height, int x, int y,
                       uint16_t pose, bool flip, uint16_t palette);
bool Dkc1GhostSkinDrawHalf(uint32_t *pixels, int width, int height, int x, int y,
                           const char *skin, uint16_t frame, bool flip, int kong,
                           uint16_t palette);
