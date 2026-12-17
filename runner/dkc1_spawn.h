#ifndef DKC1_SPAWN_H
#define DKC1_SPAWN_H

#include <stdint.h>

/* The initializer the level object lists use most for this sprite id
 * ($0D45), or 0 when no level places that sprite. */
uint16_t Dkc1SpawnDefaultInitializer(unsigned sprite);

/* The sprite id an initializer builds, or -1 when no level uses it. */
int Dkc1SpawnInitializerSprite(uint16_t initializer);

/* The sprite ids that have a default initializer, in order; returns the count. */
int Dkc1SpawnSprites(uint8_t *ids, int max);

/* Place a new actor with the cartridge's level-object sequence. Call only
 * between frames, inside a level. Returns its actor slot, or -1. */
int Dkc1SpawnActor(uint16_t initializer, uint16_t x, uint16_t y);

#endif
