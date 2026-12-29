#pragma once
/* Online ghost co-op: up to sixteen players share where their Kong is over
 * UDP. Each player runs their own game; the others appear as ghosts. One
 * player hosts (the only one who needs an open port) and relays every
 * packet, so clients only ever talk to the host.
 *
 * Nothing here reads or writes the emulated machine: the caller passes the
 * local Kong's state in and draws the peers it gets back. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  kDkc1NetMaxPlayers = 16,
  kDkc1NetNameMax = 15,
  kDkc1NetChatMax = 95,
  kDkc1NetSkinMax = 23,
  kDkc1NetDefaultPort = 27615,
};

typedef struct Dkc1NetPlayerState {
  uint16_t entrance; /* $003E: the level area the Kong is in */
  uint16_t x, y;     /* actor world position */
  uint16_t pose;     /* $0D11: graphics frame */
  uint8_t in_level;
  uint8_t facing_left;
  uint8_t kong; /* 1 Donkey, 2 Diddy */
  /* The look, sent after the fields above; older builds ignore it.
   * palette: the Kong's palette pointer in bank $BC (0: unknown).
   * kong_dx/dy: where the Kong is drawn from, relative to x, y (on an animal
   * buddy another actor draws him). */
  uint16_t palette;
  int16_t kong_dx, kong_dy;
  /* What he rides: an animal buddy (behind him) or a mine cart (in front). */
  uint8_t has_prop, prop_front, prop_flip;
  uint16_t prop_pose, prop_palette;
  int16_t prop_dx, prop_dy;
  /* The character skin he wears ("" for none), its picture, and where that
   * picture stands relative to the Kong, in screen pixels. */
  char skin[kDkc1NetSkinMax + 1];
  uint16_t skin_frame;
  int16_t skin_dx, skin_dy;
  uint8_t skin_flip;
} Dkc1NetPlayerState;

/* Shared world mode: what one player reports and what the host hands back.
 * progress is the save's per-level table ($0583-$0682), merged with OR;
 * consumed holds the level objects (records 0-255) defeated or taken in
 * the room whose object table is room (0 = not in a level). */
enum { kDkc1NetProgressSize = 256, kDkc1NetConsumedSize = 32 };
typedef struct Dkc1NetWorld {
  uint16_t room;
  uint8_t consumed[kDkc1NetConsumedSize];
  uint8_t progress[kDkc1NetProgressSize];
  uint8_t has_progress; /* 0 while the player has no game file loaded */
  uint8_t boss_hp;      /* hits the room's boss still needs, kDkc1NetNoBoss if none */
} Dkc1NetWorld;
enum { kDkc1NetNoBoss = 0xff };

typedef struct Dkc1NetPeer {
  bool present;
  bool has_state;
  char name[kDkc1NetNameMax + 1];
  Dkc1NetPlayerState state;
} Dkc1NetPeer;

typedef enum Dkc1NetMode {
  kDkc1NetOff,
  kDkc1NetHosting,
  kDkc1NetConnecting,
  kDkc1NetConnected,
} Dkc1NetMode;

typedef enum Dkc1NetEventType {
  kDkc1NetEventJoin,     /* player, name */
  kDkc1NetEventLeave,    /* player, name */
  kDkc1NetEventChat,     /* player, name, text */
  kDkc1NetEventConnected,
  kDkc1NetEventClosed,   /* text: why */
} Dkc1NetEventType;

typedef struct Dkc1NetEvent {
  Dkc1NetEventType type;
  int player;
  char name[kDkc1NetNameMax + 1];
  char text[kDkc1NetChatMax + 1];
} Dkc1NetEvent;

/* Opens a session. Both close any previous one first. */
bool Dkc1NetHost(int port, const char *name, char *error, size_t error_size);
bool Dkc1NetJoin(const char *address, const char *name, char *error,
                 size_t error_size);
void Dkc1NetLeave(void);
/* "address:port" for a copy of the game on this computer; false when offline. */
bool Dkc1NetWhere(char *out, size_t size);
int Dkc1NetPort(void); /* the port we host on, 0 when we do not */

Dkc1NetMode Dkc1NetGetMode(void);
int Dkc1NetLocalId(void); /* -1 until the host has accepted us */
const Dkc1NetPeer *Dkc1NetGetPeer(int id);

/* Once per presented frame: sends the local state and reads the network. */
void Dkc1NetTick(const Dkc1NetPlayerState *local);
bool Dkc1NetPollEvent(Dkc1NetEvent *event);
bool Dkc1NetSay(const char *text);

/* Shared world mode. The host decides: its choice reaches every client in
 * the welcome and roster packets. Before hosting it is just the preference
 * the next Dkc1NetHost uses. */
void Dkc1NetSetShared(bool shared);
bool Dkc1NetShared(void);
/* Every few frames while shared: report the local world. The host merges
 * what everyone reports; Dkc1NetTakeWorld returns the merged world for the
 * local player's room once something new arrived (false otherwise). */
void Dkc1NetSendWorld(const Dkc1NetWorld *local);
bool Dkc1NetTakeWorld(Dkc1NetWorld *merged);

/* The player screens (dkc1_screens.h): a payload of up to 500 bytes, handed
 * to everyone in the session as it is. Hosts without them drop it. */
void Dkc1NetSendScreen(const uint8_t *data, size_t len);
