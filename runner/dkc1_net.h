#pragma once
/* Online ghost co-op: up to four players share where their Kong is over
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
  kDkc1NetMaxPlayers = 4,
  kDkc1NetNameMax = 15,
  kDkc1NetChatMax = 95,
  kDkc1NetDefaultPort = 27615,
};

typedef struct Dkc1NetPlayerState {
  uint16_t entrance; /* $003E: the level area the Kong is in */
  uint16_t x, y;     /* actor world position */
  uint16_t pose;     /* $0D11: graphics frame */
  uint8_t in_level;
  uint8_t facing_left;
  uint8_t kong; /* 1 Donkey, 2 Diddy */
} Dkc1NetPlayerState;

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

Dkc1NetMode Dkc1NetGetMode(void);
int Dkc1NetLocalId(void); /* -1 until the host has accepted us */
const Dkc1NetPeer *Dkc1NetGetPeer(int id);

/* Once per presented frame: sends the local state and reads the network. */
void Dkc1NetTick(const Dkc1NetPlayerState *local);
bool Dkc1NetPollEvent(Dkc1NetEvent *event);
bool Dkc1NetSay(const char *text);
