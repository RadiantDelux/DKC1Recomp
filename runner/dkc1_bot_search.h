#pragma once
/* What dkc1_bots.c shares with the search for whole runs (dkc1_bot_search.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

unsigned Dkc1BotRam16(uint32_t address);
bool Dkc1BotInLevel(void);
/* From the map of a new game into a level, always frame for frame the same:
 * loads the map and plays until the level's picture is fully there. */
bool Dkc1BotEnterFromMap(const uint8_t *map, size_t map_size, int entrance);
/* 0: playing, 1: through the goal or the boss beaten, 2: lost. */
int Dkc1BotOutcome(void);
int Dkc1BotBossHits(void); /* hits the boss still needs, -1 without one */

/* "<rom> --learn <entrance hex> <seconds> <seed> <file>" */
int Dkc1BotLearn(const uint8_t *map, size_t map_size, int entrance, int seconds,
                 unsigned seed, const char *out);
/* "<rom> --vary <entrance hex> <seconds> <seed> <file>": more ways like the
 * file's first run. */
int Dkc1BotVary(const uint8_t *map, size_t map_size, int entrance, int seconds,
                unsigned seed, const char *path);
