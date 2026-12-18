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

/* Pixel bounds of a pose relative to the actor position (feet at y = 0). */
bool Dkc1GhostBounds(uint16_t pose, int *x0, int *y0, int *x1, int *y1);

/* Draws onto an XRGB8888 buffer. (x, y) is the actor position on screen;
 * kong 1 is Donkey, 2 Diddy; alpha 0..255. */
void Dkc1GhostDraw(uint8_t *pixels, size_t pitch, int width, int height,
                   int x, int y, uint16_t pose, bool facing_left, int kong,
                   int alpha);
