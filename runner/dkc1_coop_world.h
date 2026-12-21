#pragma once
/* Shared world mode for online play: level progress, defeated enemies and
 * taken items are copied between the players' games.
 *
 * Progress is the save's per-level table at $0583-$0682. The game only
 * ever ORs bits into it (BC:B946 sets the cleared, Kong and bonus-room
 * bits; B8:9526 copies it from a save file), so the players' tables are
 * merged with OR.
 *
 * Level objects are the type-1 records of the room's object table
 * ($BD:8000 indexed by the entrance $003E). $192B+record holds the actor
 * slot a record lives in, or 0 when it may spawn. Scrolling an actor away
 * clears that byte (BD:F570) so it comes back; defeating or taking it
 * frees the actor (BD:F476) and leaves the byte set, so it stays gone. A
 * record whose actor vanished while its byte stayed set is therefore one
 * the local player used up. Another player's used-up records are applied
 * the same way: a record that has not spawned gets a non-zero byte, and a
 * live one is freed like BD:F476 does, unless it touches the player (it
 * may be held or ridden), in which case it waits.
 *
 * Only enemies that can be defeated and items that are taken are shared
 * (SharedSprite in the .c file); helpers that remove themselves, barrels,
 * animal crates and invincible enemies stay local.
 *
 * Nothing here runs unless the shared mode is on. */

#include <stdbool.h>
#include <stdint.h>

#include "dkc1_net.h"

/* The place an entrance leads to, as the game itself names it for
 * checkpoints (BC:BAB1): a level's main entrance, its checkpoint and the
 * ways back from its bonus rooms all give the same value. */
uint16_t Dkc1CoopPlace(uint16_t entrance);

void Dkc1CoopWorldReset(void);
/* After each game frame: notices the local player's used-up records and
 * fills the world to report. player_x/y: the local Kong. Returns the
 * memory writes made to replay boss hits. */
int Dkc1CoopWorldFrame(bool in_level, uint16_t player_x, uint16_t player_y,
                        Dkc1NetWorld *local);
/* Applies the merged world. Returns how many WRAM writes it made. */
int Dkc1CoopWorldApply(const Dkc1NetWorld *merged, uint16_t player_x,
                       uint16_t player_y);
