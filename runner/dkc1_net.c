#include "dkc1_net.h"

#include "dkc1_screens.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET NetSocket;
#define kNoSocket INVALID_SOCKET
#define CloseSocket closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int NetSocket;
#define kNoSocket (-1)
#define CloseSocket close
#endif

/* Wire format: "DKN" + protocol version, packet type, sender id, payload.
 * Multi-byte values are little-endian. */
enum { kProtocol = 3 }; /* 2: sixteen players, shared world; 3: shared bosses */
enum {
  kPacketHello = 1,   /* client -> host: name */
  kPacketWelcome,     /* host -> client: your id */
  kPacketReject,      /* host -> client: reason text */
  kPacketState,       /* anyone, relayed by the host */
  kPacketRoster,      /* host -> clients: who is in */
  kPacketChat,        /* anyone, relayed by the host: sequence, text */
  kPacketBye,         /* leaving */
  kPacketWorld,       /* shared mode: client -> host its world, host -> client the merged one */
  kPacketScreen,      /* anyone, relayed by the host: dkc1_screens.c */
};
enum {
  kHeaderSize = 6,
  kStatePayload = 11,
  /* After it, the look: 20 fixed bytes, the first its version and the last
   * the length of the skin id; with a skin, the id and 7 more bytes. */
  kLookVersion = 1,
  kLookFixed = 20,
  kSkinFixed = 7,
  kMaxPacket = 512, /* the roster is 16 x 16 bytes */
  kHelloRetryFrames = 30,
  kConnectGiveUpFrames = 600,
  kTimeoutFrames = 600, /* ten seconds without a packet */
  kRosterFrames = 60,
  kRepeat = 3,          /* chat and goodbyes are sent this many times */
  kMaxEvents = 32,
  kWorldPayload = 4 + kDkc1NetConsumedSize + kDkc1NetProgressSize,
  kMaxRooms = 64,
  kRoomForgetFrames = 120, /* a room nobody is in is forgotten after 2 s */
};

typedef struct Room {
  uint16_t room; /* 0: free */
  uint8_t consumed[kDkc1NetConsumedSize];
  uint8_t boss_hp; /* the fewest hits left anyone reported */
  uint32_t idle_frames;
} Room;

typedef struct Slot {
  Dkc1NetPeer peer;
  struct sockaddr_in addr; /* host only: where this client lives */
  uint32_t silent_frames;
  int last_chat; /* -1 before the first one: duplicate filter */
  uint16_t room; /* host: the room this player last reported */
} Slot;

static struct {
  Dkc1NetMode mode;
  NetSocket sock;
  int local_id;
  struct sockaddr_in host_addr; /* client only */
  char name[kDkc1NetNameMax + 1];
  Slot slots[kDkc1NetMaxPlayers];
  uint32_t frames, silent_frames;
  uint16_t chat_seq;
  Dkc1NetEvent events[kMaxEvents];
  int event_head, event_count;
  bool shared, shared_pref;
  /* Host: the merged world. Client: the last world the host sent. */
  uint8_t progress[kDkc1NetProgressSize];
  bool any_progress;
  Room rooms[kMaxRooms];
  Dkc1NetWorld received;
  bool world_fresh;
} s_session_net = {.sock = kNoSocket, .local_id = -1};

static void SetError(char *error, size_t size, const char *text) {
  if (error && size) snprintf(error, size, "%s", text);
}

static void CleanName(char *out, const char *in) {
  size_t n = 0;
  for (; in && *in && n < kDkc1NetNameMax; in++)
    if ((unsigned char)*in >= 32 && (unsigned char)*in < 127) out[n++] = *in;
  out[n] = 0;
  if (!n) snprintf(out, kDkc1NetNameMax + 1, "Player");
}

static void CleanText(char *out, size_t size, const uint8_t *in, size_t len) {
  size_t n = 0;
  for (size_t i = 0; i < len && in[i] && n + 1 < size; i++)
    if (in[i] >= 32 && in[i] < 127) out[n++] = (char)in[i];
  out[n] = 0;
}

static void PushEvent(Dkc1NetEventType type, int player, const char *text) {
  if (s_session_net.event_count == kMaxEvents) return;
  Dkc1NetEvent *e =
      &s_session_net.events[(s_session_net.event_head + s_session_net.event_count++) % kMaxEvents];
  memset(e, 0, sizeof *e);
  e->type = type;
  e->player = player;
  if (player >= 0 && player < kDkc1NetMaxPlayers)
    snprintf(e->name, sizeof e->name, "%s", s_session_net.slots[player].peer.name);
  if (text) snprintf(e->text, sizeof e->text, "%s", text);
}

static bool SocketInit(void) {
#ifdef _WIN32
  static bool started;
  if (!started) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return false;
    started = true;
  }
#endif
  return true;
}

static int s_host_port;
/* Where another copy of the game on this computer joins this session. */
bool Dkc1NetWhere(char *out, size_t size) {
  if (s_session_net.mode == kDkc1NetHosting) {
    snprintf(out, size, "127.0.0.1:%d", s_host_port);
    return true;
  }
  if (s_session_net.mode != kDkc1NetConnected) return false;
  const uint8_t *ip = (const uint8_t *)&s_session_net.host_addr.sin_addr.s_addr;
  snprintf(out, size, "%d.%d.%d.%d:%d", ip[0], ip[1], ip[2], ip[3], ntohs(s_session_net.host_addr.sin_port));
  return true;
}

int Dkc1NetPort(void) { return s_session_net.mode == kDkc1NetHosting ? s_host_port : 0; }

static bool OpenSocket(int port, char *error, size_t error_size) {
  if (!SocketInit()) { SetError(error, error_size, "network unavailable"); return false; }
  NetSocket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) { SetError(error, error_size, "cannot open a UDP socket"); return false; }
#ifdef _WIN32
  u_long on = 1;
  ioctlsocket(s, FIONBIO, &on);
#else
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((uint16_t)port);
  if (bind(s, (struct sockaddr *)&a, sizeof a) != 0) {
    CloseSocket(s);
    SetError(error, error_size, port ? "that port is already in use" : "cannot bind a UDP socket");
    return false;
  }
  s_session_net.sock = s;
  return true;
}

/* DKC1_NET_STATS=1 prints the traffic every ten seconds, IP and UDP headers
 * included. */
enum { kUdpOverhead = 28 };
static size_t s_sent_bytes, s_sent_screen_bytes, s_got_bytes;
static void NetStats(void) {
  static int on = -1;
  if (on < 0) { const char *e = getenv("DKC1_NET_STATS"); on = e && *e == '1'; }
  if (!on || s_session_net.frames % 600) return;
  fprintf(stderr, "[net-stats] out %zu bytes/s (screens %zu), in %zu bytes/s\n",
          s_sent_bytes / 10, s_sent_screen_bytes / 10, s_got_bytes / 10);
  s_sent_bytes = s_sent_screen_bytes = s_got_bytes = 0;
}

static void SendTo(const struct sockaddr_in *to, const uint8_t *data, size_t len) {
  if (s_session_net.sock == kNoSocket) return;
  s_sent_bytes += len + kUdpOverhead;
  if (data[4] == kPacketScreen) s_sent_screen_bytes += len + kUdpOverhead;
  sendto(s_session_net.sock, (const char *)data, (int)len, 0, (const struct sockaddr *)to,
         sizeof *to);
}

static size_t Header(uint8_t *p, int type, int from) {
  p[0] = 'D'; p[1] = 'K'; p[2] = 'N'; p[3] = kProtocol;
  p[4] = (uint8_t)type;
  p[5] = (uint8_t)from;
  return kHeaderSize;
}

static void Put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t Get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static bool SameAddr(const struct sockaddr_in *a, const struct sockaddr_in *b) {
  return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

/* AI players do not look at each other: they get the places and screens of
 * people only (whose screens also say that somebody is watching). */
static bool IsAi(int id) {
  return id >= 0 && id < kDkc1NetMaxPlayers && !strncmp(s_session_net.slots[id].peer.name, "AI ", 3);
}
static bool OfNoUse(const uint8_t *data, size_t len, int to) {
  return len > 5 && (data[4] == kPacketScreen || data[4] == kPacketState) && IsAi(data[5]) && IsAi(to);
}

/* Host: to every client but one (-1 for all). Client: to the host. */
static void Broadcast(const uint8_t *data, size_t len, int except) {
  if (s_session_net.mode == kDkc1NetHosting) {
    for (int i = 0; i < kDkc1NetMaxPlayers; i++)
      if (i != s_session_net.local_id && i != except && s_session_net.slots[i].peer.present &&
          !OfNoUse(data, len, i))
        SendTo(&s_session_net.slots[i].addr, data, len);
  } else if (s_session_net.mode != kDkc1NetOff) {
    SendTo(&s_session_net.host_addr, data, len);
  }
}

static void SendRoster(void) {
  uint8_t p[kMaxPacket];
  size_t n = Header(p, kPacketRoster, s_session_net.local_id);
  for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
    p[n++] = s_session_net.slots[i].peer.present;
    memcpy(p + n, s_session_net.slots[i].peer.name, kDkc1NetNameMax);
    n += kDkc1NetNameMax;
  }
  p[n++] = s_session_net.shared;
  Broadcast(p, n, -1);
}

static void ClearSlot(int id) {
  memset(&s_session_net.slots[id], 0, sizeof s_session_net.slots[id]);
  s_session_net.slots[id].last_chat = -1;
}

static void Reset(void) {
  if (s_session_net.sock != kNoSocket) CloseSocket(s_session_net.sock);
  s_session_net.sock = kNoSocket;
  s_session_net.mode = kDkc1NetOff;
  s_session_net.local_id = -1;
  s_session_net.frames = s_session_net.silent_frames = 0;
  for (int i = 0; i < kDkc1NetMaxPlayers; i++) ClearSlot(i);
  s_session_net.shared = false;
  memset(s_session_net.progress, 0, sizeof s_session_net.progress);
  s_session_net.any_progress = false;
  memset(s_session_net.rooms, 0, sizeof s_session_net.rooms);
  memset(&s_session_net.received, 0, sizeof s_session_net.received);
  s_session_net.world_fresh = false;
}

static void Close(const char *why) {
  if (s_session_net.mode == kDkc1NetOff) return;
  Reset();
  PushEvent(kDkc1NetEventClosed, -1, why);
}

bool Dkc1NetHost(int port, const char *name, char *error, size_t error_size) {
  Dkc1NetLeave();
  if (port <= 0 || port > 65535) { SetError(error, error_size, "port must be 1-65535"); return false; }
  if (!OpenSocket(port, error, error_size)) return false;
  s_session_net.mode = kDkc1NetHosting;
  s_host_port = port;
  s_session_net.local_id = 0;
  s_session_net.shared = s_session_net.shared_pref;
  CleanName(s_session_net.name, name);
  s_session_net.slots[0].peer.present = true;
  memcpy(s_session_net.slots[0].peer.name, s_session_net.name, sizeof s_session_net.name);
  return true;
}

bool Dkc1NetJoin(const char *address, const char *name, char *error,
                 size_t error_size) {
  Dkc1NetLeave();
  if (!SocketInit()) { SetError(error, error_size, "network unavailable"); return false; }
  char host[256];
  int port = kDkc1NetDefaultPort;
  snprintf(host, sizeof host, "%s", address ? address : "");
  char *colon = strrchr(host, ':');
  if (colon) {
    *colon = 0;
    port = 0;
    for (const char *c = colon + 1; *c; c++) {
      if (*c < '0' || *c > '9' || port > 65535) { port = 0; break; }
      port = port * 10 + (*c - '0');
    }
  }
  if (!host[0] || port <= 0 || port > 65535) {
    SetError(error, error_size, "use address or address:port");
    return false;
  }
  struct addrinfo hints, *found = NULL;
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host, NULL, &hints, &found) != 0 || !found) {
    SetError(error, error_size, "cannot find that address");
    return false;
  }
  memcpy(&s_session_net.host_addr, found->ai_addr, sizeof s_session_net.host_addr);
  freeaddrinfo(found);
  s_session_net.host_addr.sin_port = htons((uint16_t)port);
  if (!OpenSocket(0, error, error_size)) return false;
  s_session_net.mode = kDkc1NetConnecting;
  CleanName(s_session_net.name, name);
  return true;
}

void Dkc1NetLeave(void) {
  if (s_session_net.mode == kDkc1NetOff) return;
  uint8_t p[kHeaderSize];
  Header(p, kPacketBye, s_session_net.local_id < 0 ? 255 : s_session_net.local_id);
  for (int r = 0; r < kRepeat; r++) Broadcast(p, sizeof p, -1);
  Reset();
}

Dkc1NetMode Dkc1NetGetMode(void) { return s_session_net.mode; }
int Dkc1NetLocalId(void) { return s_session_net.local_id; }

const Dkc1NetPeer *Dkc1NetGetPeer(int id) {
  if (id < 0 || id >= kDkc1NetMaxPlayers || !s_session_net.slots[id].peer.present) return NULL;
  return &s_session_net.slots[id].peer;
}

bool Dkc1NetPollEvent(Dkc1NetEvent *event) {
  if (!s_session_net.event_count) return false;
  *event = s_session_net.events[s_session_net.event_head];
  s_session_net.event_head = (s_session_net.event_head + 1) % kMaxEvents;
  s_session_net.event_count--;
  return true;
}

static void DropClient(int id, const char *why) {
  (void)why;
  PushEvent(kDkc1NetEventLeave, id, NULL);
  ClearSlot(id);
  SendRoster();
}

static void HandleChat(int from, const uint8_t *p, size_t len, const uint8_t *raw, size_t raw_len) {
  if (len < 2 || from < 0 || from >= kDkc1NetMaxPlayers || from == s_session_net.local_id) return;
  /* Every copy is relayed, so a copy lost on the way to the host does not
   * cost the other clients theirs; they drop duplicates themselves. */
  if (s_session_net.mode == kDkc1NetHosting) Broadcast(raw, raw_len, from);
  Slot *s = &s_session_net.slots[from];
  const int seq = Get16(p);
  if (s->last_chat == seq) return;
  s->last_chat = seq;
  char text[kDkc1NetChatMax + 1];
  CleanText(text, sizeof text, p + 2, len - 2);
  if (!text[0]) return;
  PushEvent(kDkc1NetEventChat, from, text);
}

static size_t PutLook(uint8_t *p, const Dkc1NetPlayerState *st) {
  p[0] = kLookVersion;
  p[1] = (uint8_t)((st->has_prop ? 1 : 0) | (st->prop_front ? 2 : 0) |
                   (st->prop_flip ? 4 : 0) | (st->skin_flip ? 8 : 0));
  Put16(p + 2, st->palette);
  Put16(p + 4, (uint16_t)st->kong_dx);
  Put16(p + 6, (uint16_t)st->kong_dy);
  Put16(p + 8, st->prop_pose);
  Put16(p + 10, st->prop_palette);
  Put16(p + 12, (uint16_t)st->prop_dx);
  Put16(p + 14, (uint16_t)st->prop_dy);
  memset(p + 16, 0, 3); /* reserved */
  const size_t len = strlen(st->skin);
  p[19] = (uint8_t)len;
  size_t n = kLookFixed;
  if (!len) return n;
  memcpy(p + n, st->skin, len);
  n += len;
  Put16(p + n, st->skin_frame);
  Put16(p + n + 2, (uint16_t)st->skin_dx);
  Put16(p + n + 4, (uint16_t)st->skin_dy);
  p[n + 6] = 0;
  return n + kSkinFixed;
}

/* Whatever is missing or malformed leaves the plain Kong. */
static void ParseLook(const uint8_t *p, size_t len, Dkc1NetPlayerState *st) {
  st->palette = 0;
  st->kong_dx = st->kong_dy = 0;
  st->has_prop = 0;
  st->skin[0] = 0;
  if (len < kLookFixed || p[0] != kLookVersion) return;
  st->has_prop = p[1] & 1;
  st->prop_front = (p[1] >> 1) & 1;
  st->prop_flip = (p[1] >> 2) & 1;
  st->skin_flip = (p[1] >> 3) & 1;
  st->palette = Get16(p + 2);
  st->kong_dx = (int16_t)Get16(p + 4);
  st->kong_dy = (int16_t)Get16(p + 6);
  st->prop_pose = Get16(p + 8);
  st->prop_palette = Get16(p + 10);
  st->prop_dx = (int16_t)Get16(p + 12);
  st->prop_dy = (int16_t)Get16(p + 14);
  const size_t n = p[19];
  if (!n || n > kDkc1NetSkinMax || len < kLookFixed + n + kSkinFixed) return;
  for (size_t i = 0; i < n; i++) {
    const uint8_t c = p[kLookFixed + i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-'))
      return;
  }
  memcpy(st->skin, p + kLookFixed, n);
  st->skin[n] = 0;
  const uint8_t *e = p + kLookFixed + n;
  st->skin_frame = Get16(e);
  st->skin_dx = (int16_t)Get16(e + 2);
  st->skin_dy = (int16_t)Get16(e + 4);
}

static void HandleState(int from, const uint8_t *p, size_t len) {
  if (len < kStatePayload || from < 0 || from >= kDkc1NetMaxPlayers || from == s_session_net.local_id) return;
  Dkc1NetPeer *peer = &s_session_net.slots[from].peer;
  if (!peer->present) return;
  peer->state.entrance = Get16(p);
  peer->state.x = Get16(p + 2);
  peer->state.y = Get16(p + 4);
  peer->state.pose = Get16(p + 6);
  peer->state.in_level = p[8] & 1;
  peer->state.facing_left = (p[8] >> 1) & 1;
  peer->state.kong = p[9];
  ParseLook(p + kStatePayload, len - kStatePayload, &peer->state);
  peer->has_state = true;
}

/* Shared world ------------------------------------------------------------ */

static size_t PutWorld(uint8_t *p, const Dkc1NetWorld *w) {
  Put16(p, w->room);
  p[2] = w->has_progress ? 1 : 0;
  memcpy(p + 3, w->consumed, kDkc1NetConsumedSize);
  memcpy(p + 3 + kDkc1NetConsumedSize, w->progress, kDkc1NetProgressSize);
  p[3 + kDkc1NetConsumedSize + kDkc1NetProgressSize] = w->boss_hp;
  return kWorldPayload;
}

static bool ParseWorld(const uint8_t *p, size_t len, Dkc1NetWorld *w) {
  if (len < kWorldPayload) return false;
  w->room = Get16(p);
  w->has_progress = p[2] & 1;
  memcpy(w->consumed, p + 3, kDkc1NetConsumedSize);
  memcpy(w->progress, p + 3 + kDkc1NetConsumedSize, kDkc1NetProgressSize);
  w->boss_hp = p[3 + kDkc1NetConsumedSize + kDkc1NetProgressSize];
  return true;
}

static Room *FindRoom(uint16_t room, bool create) {
  Room *free_room = NULL;
  for (int i = 0; i < kMaxRooms; i++) {
    if (s_session_net.rooms[i].room == room) return &s_session_net.rooms[i];
    if (!s_session_net.rooms[i].room && !free_room) free_room = &s_session_net.rooms[i];
  }
  if (!create || !free_room) return NULL;
  memset(free_room, 0, sizeof *free_room);
  free_room->room = room;
  free_room->boss_hp = kDkc1NetNoBoss;
  return free_room;
}

/* Host: fold one player's report into the merged world. */
static void MergeWorld(int id, const Dkc1NetWorld *w) {
  if (!s_session_net.shared || id < 0 || id >= kDkc1NetMaxPlayers) return;
  s_session_net.slots[id].room = w->room;
  if (w->has_progress) {
    for (int i = 0; i < kDkc1NetProgressSize; i++) s_session_net.progress[i] |= w->progress[i];
    s_session_net.any_progress = true;
  }
  Room *r = w->room ? FindRoom(w->room, true) : NULL;
  if (r) {
    for (int i = 0; i < kDkc1NetConsumedSize; i++) r->consumed[i] |= w->consumed[i];
    if (w->boss_hp < r->boss_hp) r->boss_hp = w->boss_hp;
    r->idle_frames = 0;
  }
}

/* Host: the merged world as seen from one room. */
static void MergedFor(uint16_t room, Dkc1NetWorld *w) {
  memset(w, 0, sizeof *w);
  w->room = room;
  w->boss_hp = kDkc1NetNoBoss;
  w->has_progress = s_session_net.any_progress;
  memcpy(w->progress, s_session_net.progress, sizeof w->progress);
  const Room *r = room ? FindRoom(room, false) : NULL;
  if (r) {
    memcpy(w->consumed, r->consumed, sizeof w->consumed);
    w->boss_hp = r->boss_hp;
  }
}

static void ForgetEmptyRooms(void) {
  for (int i = 0; i < kMaxRooms; i++) {
    Room *r = &s_session_net.rooms[i];
    if (!r->room) continue;
    bool used = false;
    for (int k = 0; k < kDkc1NetMaxPlayers && !used; k++)
      used = s_session_net.slots[k].peer.present && s_session_net.slots[k].room == r->room;
    if (used) r->idle_frames = 0;
    else if (++r->idle_frames > kRoomForgetFrames) memset(r, 0, sizeof *r);
  }
}

void Dkc1NetSetShared(bool shared) {
  s_session_net.shared_pref = shared;
  if (s_session_net.mode == kDkc1NetHosting && s_session_net.shared != shared) {
    s_session_net.shared = shared;
    SendRoster();
  }
}

bool Dkc1NetShared(void) {
  return s_session_net.mode == kDkc1NetOff ? s_session_net.shared_pref : s_session_net.shared;
}

void Dkc1NetSendWorld(const Dkc1NetWorld *local) {
  if (!local || !s_session_net.shared) return;
  uint8_t p[kMaxPacket];
  if (s_session_net.mode == kDkc1NetConnected) {
    const size_t n = Header(p, kPacketWorld, s_session_net.local_id);
    SendTo(&s_session_net.host_addr, p, n + PutWorld(p + n, local));
  } else if (s_session_net.mode == kDkc1NetHosting) {
    MergeWorld(s_session_net.local_id, local);
    for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
      const Slot *s = &s_session_net.slots[i];
      if (i == s_session_net.local_id || !s->peer.present) continue;
      Dkc1NetWorld w;
      MergedFor(s->room, &w);
      const size_t n = Header(p, kPacketWorld, s_session_net.local_id);
      SendTo(&s->addr, p, n + PutWorld(p + n, &w));
    }
    MergedFor(local->room, &s_session_net.received);
    s_session_net.world_fresh = true;
  }
}

bool Dkc1NetTakeWorld(Dkc1NetWorld *merged) {
  if (!s_session_net.shared || !s_session_net.world_fresh) return false;
  s_session_net.world_fresh = false;
  *merged = s_session_net.received;
  return true;
}

static void HostReceive(const struct sockaddr_in *from, const uint8_t *p, size_t len) {
  const int type = p[4];
  int id = -1;
  for (int i = 1; i < kDkc1NetMaxPlayers; i++)
    if (s_session_net.slots[i].peer.present && SameAddr(&s_session_net.slots[i].addr, from)) id = i;
  if (type == kPacketHello) {
    uint8_t out[kMaxPacket];
    if (id < 0) {
      for (int i = 1; i < kDkc1NetMaxPlayers && id < 0; i++)
        if (!s_session_net.slots[i].peer.present) id = i;
      if (id < 0) {
        size_t n = Header(out, kPacketReject, s_session_net.local_id);
        const char *why = "the game is full";
        memcpy(out + n, why, strlen(why));
        SendTo(from, out, n + strlen(why));
        return;
      }
      ClearSlot(id);
      Slot *s = &s_session_net.slots[id];
      s->peer.present = true;
      s->addr = *from;
      char name[kDkc1NetNameMax + 1];
      CleanText(name, sizeof name, p + kHeaderSize, len - kHeaderSize);
      CleanName(s->peer.name, name);
      PushEvent(kDkc1NetEventJoin, id, NULL);
    }
    size_t n = Header(out, kPacketWelcome, s_session_net.local_id);
    out[n++] = (uint8_t)id;
    out[n++] = s_session_net.shared;
    SendTo(from, out, n);
    SendRoster();
    return;
  }
  if (id < 0) return; /* not one of ours */
  s_session_net.slots[id].silent_frames = 0;
  if (type == kPacketState) {
    HandleState(id, p + kHeaderSize, len - kHeaderSize);
    uint8_t out[kMaxPacket];
    memcpy(out, p, len);
    out[5] = (uint8_t)id; /* trust the address, not the sender field */
    Broadcast(out, len, id);
  } else if (type == kPacketScreen) {
    uint8_t out[kMaxPacket];
    memcpy(out, p, len);
    out[5] = (uint8_t)id;
    Broadcast(out, len, id);
    Dkc1ScreensReceive(id, p + kHeaderSize, len - kHeaderSize);
  } else if (type == kPacketChat) {
    uint8_t out[kMaxPacket];
    memcpy(out, p, len);
    out[5] = (uint8_t)id;
    HandleChat(id, p + kHeaderSize, len - kHeaderSize, out, len);
  } else if (type == kPacketWorld) {
    Dkc1NetWorld w;
    if (ParseWorld(p + kHeaderSize, len - kHeaderSize, &w)) MergeWorld(id, &w);
  } else if (type == kPacketBye) {
    DropClient(id, "left");
  }
}

static void ClientReceive(const struct sockaddr_in *from, const uint8_t *p, size_t len) {
  if (!SameAddr(from, &s_session_net.host_addr)) return;
  s_session_net.silent_frames = 0;
  const int type = p[4], sender = p[5];
  const uint8_t *body = p + kHeaderSize;
  const size_t body_len = len - kHeaderSize;
  if (type == kPacketWelcome && body_len >= 1 && body[0] < kDkc1NetMaxPlayers) {
    if (s_session_net.mode == kDkc1NetConnecting) {
      s_session_net.mode = kDkc1NetConnected;
      s_session_net.local_id = body[0];
      s_session_net.shared = body_len >= 2 && body[1];
      PushEvent(kDkc1NetEventConnected, -1, NULL);
    }
  } else if (type == kPacketReject) {
    char why[kDkc1NetChatMax + 1];
    CleanText(why, sizeof why, body, body_len);
    Close(why[0] ? why : "the host refused");
  } else if (s_session_net.mode != kDkc1NetConnected) {
    return;
  } else if (type == kPacketRoster &&
             body_len >= kDkc1NetMaxPlayers * (1 + kDkc1NetNameMax)) {
    for (int i = 0; i < kDkc1NetMaxPlayers; i++) {
      const uint8_t *e = body + i * (1 + kDkc1NetNameMax);
      Dkc1NetPeer *peer = &s_session_net.slots[i].peer;
      const bool was = peer->present;
      if (e[0]) {
        char name[kDkc1NetNameMax + 1];
        CleanText(name, sizeof name, e + 1, kDkc1NetNameMax);
        peer->present = true;
        CleanName(peer->name, name);
        if (!was && i != s_session_net.local_id) PushEvent(kDkc1NetEventJoin, i, NULL);
      } else if (was) {
        if (i != s_session_net.local_id) PushEvent(kDkc1NetEventLeave, i, NULL);
        ClearSlot(i);
      }
    }
    if (body_len > kDkc1NetMaxPlayers * (1 + kDkc1NetNameMax))
      s_session_net.shared = body[kDkc1NetMaxPlayers * (1 + kDkc1NetNameMax)] != 0;
  } else if (type == kPacketState) {
    HandleState(sender, body, body_len);
  } else if (type == kPacketScreen) {
    if (sender < kDkc1NetMaxPlayers && sender != s_session_net.local_id &&
        s_session_net.slots[sender].peer.present)
      Dkc1ScreensReceive(sender, body, body_len);
  } else if (type == kPacketChat) {
    HandleChat(sender, body, body_len, p, len);
  } else if (type == kPacketWorld) {
    Dkc1NetWorld w;
    if (ParseWorld(body, body_len, &w)) {
      s_session_net.received = w;
      s_session_net.world_fresh = true;
    }
  } else if (type == kPacketBye) {
    Close("the host left");
  }
}

static void Receive(void) {
  uint8_t p[kMaxPacket];
  for (int budget = 256; budget > 0 && s_session_net.sock != kNoSocket; budget--) {
    struct sockaddr_in from;
    socklen_t from_len = sizeof from;
    const int n = (int)recvfrom(s_session_net.sock, (char *)p, sizeof p, 0,
                                (struct sockaddr *)&from, &from_len);
    if (n <= 0) break;
    s_got_bytes += (size_t)n + kUdpOverhead;
    if (n < kHeaderSize || memcmp(p, "DKN", 3) != 0 || p[3] != kProtocol) continue;
    if (s_session_net.mode == kDkc1NetHosting) HostReceive(&from, p, (size_t)n);
    else ClientReceive(&from, p, (size_t)n);
  }
}

void Dkc1NetTick(const Dkc1NetPlayerState *local) {
  if (s_session_net.mode == kDkc1NetOff) return;
  s_session_net.frames++;
  NetStats();
  Receive();
  if (s_session_net.mode == kDkc1NetOff) return;
  uint8_t p[kMaxPacket];
  if (s_session_net.mode == kDkc1NetConnecting) {
    if (++s_session_net.silent_frames > kConnectGiveUpFrames) { Close("no answer from the host"); return; }
    if (s_session_net.silent_frames % kHelloRetryFrames == 1) {
      size_t n = Header(p, kPacketHello, 255);
      memcpy(p + n, s_session_net.name, strlen(s_session_net.name));
      SendTo(&s_session_net.host_addr, p, n + strlen(s_session_net.name));
    }
    return;
  }
  if (s_session_net.mode == kDkc1NetConnected && ++s_session_net.silent_frames > kTimeoutFrames) {
    Close("lost the connection to the host");
    return;
  }
  if (s_session_net.mode == kDkc1NetHosting) {
    for (int i = 1; i < kDkc1NetMaxPlayers; i++)
      if (s_session_net.slots[i].peer.present && ++s_session_net.slots[i].silent_frames > kTimeoutFrames)
        DropClient(i, "timed out");
    if (s_session_net.frames % kRosterFrames == 0) SendRoster();
    if (s_session_net.shared) ForgetEmptyRooms();
  }
  if (local) {
    Dkc1NetPeer *me = &s_session_net.slots[s_session_net.local_id].peer;
    me->state = *local;
    me->has_state = true;
    size_t n = Header(p, kPacketState, s_session_net.local_id);
    Put16(p + n, local->entrance);
    Put16(p + n + 2, local->x);
    Put16(p + n + 4, local->y);
    Put16(p + n + 6, local->pose);
    p[n + 8] = (uint8_t)((local->in_level ? 1 : 0) | (local->facing_left ? 2 : 0));
    p[n + 9] = local->kong;
    p[n + 10] = 0;
    n += kStatePayload;
    Broadcast(p, n + PutLook(p + n, local), -1);
  }
}

bool Dkc1NetSay(const char *text) {
  if ((s_session_net.mode != kDkc1NetHosting && s_session_net.mode != kDkc1NetConnected) || !text) return false;
  uint8_t p[kMaxPacket];
  size_t n = Header(p, kPacketChat, s_session_net.local_id);
  Put16(p + n, ++s_session_net.chat_seq);
  n += 2;
  size_t len = strlen(text);
  if (len > kDkc1NetChatMax) len = kDkc1NetChatMax;
  memcpy(p + n, text, len);
  for (int r = 0; r < kRepeat; r++) Broadcast(p, n + len, -1);
  return true;
}

void Dkc1NetSendScreen(const uint8_t *data, size_t len) {
  uint8_t p[kMaxPacket];
  if (s_session_net.local_id < 0 || len > sizeof p - kHeaderSize) return;
  const size_t n = Header(p, kPacketScreen, s_session_net.local_id);
  memcpy(p + n, data, len);
  Broadcast(p, n + len, -1);
}
