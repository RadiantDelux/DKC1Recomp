#pragma once
/* AI players: copies of this program without a window or sound that join the
 * local online session and play. Their brain is the Lua mod `ai-players`;
 * here is what starts them and what runs in them. They play a new game of
 * their own and never read or write the player's saves. */

#include <stdbool.h>

/* The ROM the copies get. Call once it is known. */
void Dkc1BotsSetRom(const char *path);
/* Makes `count` AI players run (0: none; -1: changes nothing), joining the
 * session at `where` ("address:port") and following player `owner` (1-16)
 * there. Returns how many run. They end with this program. */
int Dkc1BotsSet(int count, const char *where, int owner);

/* "<rom> --bot <number> <address:port> <owner>": the whole life of one AI player. */
bool Dkc1BotRequested(int argc, char **argv);
int Dkc1BotMain(int argc, char **argv);
