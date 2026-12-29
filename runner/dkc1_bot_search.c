/* Finds whole runs through a level for the AI players, offline.
 *
 * It keeps an archive of places reached (level area, 32-pixel square, boss
 * hits left) with a snapshot of the fastest way there, goes back to one of
 * them, tries random moves from it and adds what is new or faster. Runs that
 * reach the goal are written as the buttons held, frame by frame. */
#include "dkc1_bot_search.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "common_cpu_infra.h"
#include "common_rtl.h"

enum {
  kB = 1, kY = 2, kUp = 0x10, kDown = 0x20, kLeft = 0x40, kRight = 0x80,
  kMaxCells = 1 << 16, kTable = 1 << 17, kMaxNodes = 1 << 22,
};
typedef struct Node { int parent, frames, at, count; } Node; /* inputs[at..] */
typedef struct Cell {
  uint64_t key;
  int node, x, y, hits;
  unsigned visits, born;
  bool blinking;
  int along; /* how far along a known way, see s_along */
  int safe; /* the furthest he stood on the way here: a fall into a pit is no way on */
  uint8_t *state; size_t kept; /* packed */
} Cell;

static Node *s_nodes; static int s_node_count;
static uint16_t *s_inputs; static size_t s_input_count, s_input_cap;
static Cell *s_cells; static int s_cell_count;
static int *s_table;
static size_t s_state_size, s_memory;
static uint64_t s_rng;
static int s_home; /* the area the level starts in: right is only forward there */
static bool s_calm; /* water: little there depends on the moment */

/* A snapshot is large, and little of it differs from the first one: only the
 * blocks that do are kept (a mark for each block, then the blocks). */
enum { kBlock = 64 };
static uint8_t *s_first, *s_whole; /* the first snapshot; room for one */
static size_t Marks(void) { return (s_state_size / kBlock + 8) / 8; }
static uint8_t *Pack(uint8_t *old, size_t *kept) {
  RtlSaveSnapshotToMemory(s_whole, s_state_size);
  uint8_t *out = malloc(Marks() + s_state_size + kBlock);
  memset(out, 0, Marks());
  size_t n = Marks();
  for (size_t at = 0, i = 0; at < s_state_size; at += kBlock, i++) {
    const size_t len = s_state_size - at < kBlock ? s_state_size - at : kBlock;
    if (!memcmp(s_whole + at, s_first + at, len)) continue;
    out[i >> 3] |= (uint8_t)(1 << (i & 7));
    memcpy(out + n, s_whole + at, len);
    n += len;
  }
  s_memory += n - *kept;
  *kept = n;
  free(old);
  return realloc(out, n);
}
static bool Unpack(const uint8_t *in) {
  size_t n = Marks();
  memcpy(s_whole, s_first, s_state_size);
  for (size_t at = 0, i = 0; at < s_state_size; at += kBlock, i++) {
    if (!(in[i >> 3] >> (i & 7) & 1)) continue;
    const size_t len = s_state_size - at < kBlock ? s_state_size - at : kBlock;
    memcpy(s_whole + at, in + n, len);
    n += len;
  }
  return RtlLoadSnapshotFromMemory(s_whole, s_state_size);
}

static uint32_t Rand(void) {
  s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
  return (uint32_t)(s_rng >> 16);
}
static int Range(int a, int b) { return a + (int)(Rand() % (unsigned)(b - a + 1)); }

/* Hits landed on a boss since the level began: he blinks after each. */
static int s_landed; static bool s_blinking, s_arena;
static void WatchBoss(void) {
  bool now = false;
  for (uint32_t slot = 0x06; s_arena && slot <= 0x32; slot += 2)
    if (Dkc1BotRam16(0x0d45 + slot) == 0x70 && Dkc1BotRam16(0x0ebd + slot)) now = true;
  if (now && !s_blinking) s_landed++;
  /* King K. Rool plays dead after six: his false credits count as one more. */
  if (s_home == 0x68 && s_landed == 6 && Dkc1BotRam16(0x0bc1 + (Dkc1BotRam16(0x056f) == 2 ? 4 : 2)) > 10000) s_landed = 7, now = true;
  s_blinking = now;
}

static int Leader(void) { return Dkc1BotRam16(0x056f) == 2 ? 4 : 2; }

/* Tanked Up Trouble: how full the platform's tank is, 0 to 10. */
static int Fuel(void) { return s_home == 0x30 ? (int)(Dkc1BotRam16(0x1e1b) >> 12) : 0; }

static uint64_t KeyNow(int frames, int *px, int *py, int *hits) {
  const int s = Leader();
  *px = (int)Dkc1BotRam16(0x0b19 + s);
  *py = (int16_t)Dkc1BotRam16(0x0bc1 + s);
  *hits = s_arena ? s_landed : -1;
  uint64_t key = (uint64_t)(Dkc1BotRam16(0x003e) & 0xff) << 40;
  if (*hits >= 0) /* a fight: when matters as much as where */
    return key | (uint64_t)(*hits & 15) << 48 | (uint64_t)((frames / 24) & (s_home == 0x68 && (*hits == 6 || *hits == 7) ? 0x3ff : 63)) << 24 |
           (uint64_t)((*px >> 5) & 0xfff) << 12 | (uint64_t)((*py >> 5) & 0xfff) | 1ull << 60;
  /* what moves by itself makes the same place another one a moment later */
  return key | (uint64_t)Fuel() << 28 | (uint64_t)((frames / 32) & (s_calm ? 3 : 7)) << 24 | (uint64_t)((*px >> 5) & 0xfff) << 12 |
         (uint64_t)((*py >> 5) & 0xfff);
}

static int *Slot(uint64_t key) {
  uint64_t h = key * 0x9e3779b97f4a7c15ull;
  int i = (int)(h >> 47);
  while (s_table[i] >= 0 && s_cells[s_table[i]].key != key) i = (i + 1) & (kTable - 1);
  return &s_table[i];
}

static int AddNode(int parent, const uint16_t *in, int count) {
  if (s_node_count == kMaxNodes) return -1;
  if (s_input_count + (size_t)count > s_input_cap) {
    s_input_cap = s_input_cap * 2 + 65536;
    s_inputs = realloc(s_inputs, s_input_cap * sizeof *s_inputs);
  }
  memcpy(s_inputs + s_input_count, in, (size_t)count * sizeof *in);
  s_nodes[s_node_count] = (Node){parent, (parent < 0 ? 0 : s_nodes[parent].frames) + count,
                                 (int)s_input_count, count};
  s_input_count += (size_t)count;
  return s_node_count++;
}

static void Write(const char *out, int entrance, int node) {
  const int total = s_nodes[node].frames;
  uint16_t *all = malloc((size_t)total * 2);
  for (int n = node, end = total; n >= 0; n = s_nodes[n].parent) {
    end -= s_nodes[n].count;
    memcpy(all + end, s_inputs + s_nodes[n].at, (size_t)s_nodes[n].count * 2);
  }
  FILE *f = fopen(out, "w");
  if (f) {
    fprintf(f, "%x %d ", entrance, total);
    for (int i = 0; i < total;) {
      int k = i;
      while (k < total && all[k] == all[i]) k++;
      fprintf(f, "%x.%d%s", all[i], k - i, k < total ? "," : "\n");
      i = k;
    }
    fclose(f);
  }
  free(all);
}

/* A random way to hold the pad for a while, the way people play this game:
 * mostly running to the right, with jumps, rolls and pauses. */
typedef struct Mind { int left, mode, jump, wait, roll, way, still; bool water, climb; } Mind;
static uint16_t Think(Mind *m) {
  if (m->still > 0) { /* waits for the right moment, then one clean jump */
    if (!--m->still) { m->left = Range(20, 80); m->way = Rand() % 8 ? kRight : kLeft; m->mode = Rand() % 5 ? kY : 0; m->wait = Rand() % 2 ? 0 : Range(1, 25); }
    return 0;
  }
  if (m->left-- <= 0) {
    m->left = Range(8, 60);
    const unsigned r = Rand() % 100;
    m->way = m->water ? (r < 38 ? kRight : r < 66 ? kLeft : r < 80 ? kDown : r < 88 ? kUp : r < 94 ? kRight | kDown : kLeft | kDown)
             : m->climb ? (r < 28 ? kRight : r < 50 ? kLeft : r < 92 ? kUp : r < 97 ? kDown : 0)
             : r < 74 ? kRight : r < 86 ? kLeft : r < 93 ? 0 : r < 96 ? kUp : r < 98 ? kDown : kRight | kDown;
    m->mode = Rand() % 100 < 85 ? kY : 0;
    if (m->climb && m->way == kUp) { m->left += Range(0, 60); m->wait = Rand() % 4 ? m->left : 0; m->jump = 0; }
  }
  uint16_t pad = (uint16_t)(m->way | m->mode);
  if (m->jump > 0) { m->jump--; pad |= kB; if (!m->jump) m->wait = Range(1, m->water ? 12 : 30); }
  else if (m->wait > 0) m->wait--;
  else if (m->water && (m->way & kDown) && Rand() % 4) m->wait = 8;
  else m->jump = m->water ? Range(1, 6) : Rand() % 6 == 0 ? Range(36, 75) : Rand() % 3 ? Range(10, 36) : Range(2, 10);
  if (m->roll > 0) { if (--m->roll > 3) pad &= (uint16_t)~kY; else pad |= kY; }
  else if (Rand() % 90 == 0) m->roll = 7;
  return pad;
}

static int *s_along; /* by place, 32 to a side: how far along a known way it is; NULL: none known */
static int s_goal_x = -1, s_goal_y; /* DKC1_LEARN_GOAL=<x>,<y>: towards there */
static int *s_soonest; /* by place: the fewest frames to it, whenever that was */
static bool s_tall; /* a level that does not simply go right */
/* How often it went on from around a place: a dead end gets boring. */
static unsigned short s_tried[1 << 16];
static unsigned short *Tried(const Cell *k) { return &s_tried[((k->x >> 7) & 0x1ff) << 7 | ((k->y >> 7) & 0x7f)]; }
/* In Tanked Up Trouble: how long he has lived, and how long the fuel still lasts. */
static double Riding(const Cell *k) { return s_soonest[k->key & 0xffffff] * 0.1 + (double)(k->key >> 28 & 15) * 14; }
/* A fight: sooner is better; but his cannonballs and false credits take their time. */
static double Waiting(const Cell *k) {
  const int frames = s_nodes[k->node].frames, soon = s_nodes[0].frames + (k->hits == 7 ? 2200 : 1500);
  if (s_home != 0x68 || (k->hits != 6 && k->hits != 7)) return frames * -0.03;
  return frames < soon ? frames * 0.1 : (soon - (frames - soon)) * 0.1;
}
static int Pick(void) {
  const unsigned how = Rand() % 100;
  int best = -1;
  double best_score = -1e18;
  const bool all = how < 60; /* on from the furthest that was tried the least */
  const int tries = all ? s_cell_count : how < 85 ? 12 : 1;
  for (int i = 0; i < tries; i++) {
    /* half of the candidates from the newest finds */
    int c = all ? i : (i & 1) && s_cell_count > 60 ? s_cell_count - 1 - (int)(Rand() % 60) : (int)(Rand() % (unsigned)s_cell_count);
    const Cell *k = &s_cells[c];
    double score = -3.0 * k->visits - (s_tall ? 0.3 * *Tried(k) : s_home == 0x30 ? 0.15 * *Tried(k) : 0);
    if (all) score += k->hits >= 0 ? k->hits * 400.0 + Waiting(k)
                          : s_along ? k->along * 0.12 - s_nodes[k->node].frames * 0.03
                          : s_goal_x >= 0 ? (abs(k->x - s_goal_x) + abs(k->y - s_goal_y) * (s_tall ? 2.0 : 0.5)) * -0.08 + (double)(k->key >> 28 & 15) * 14
                          : s_home == 0x30 ? (how & 1 ? Riding(k) : k->x * 0.06 + (double)(k->key >> 28 & 15) * 14)
                          : s_tall ? s_soonest[k->key & 0xffffff] * 0.08 /* it winds: far is what takes long to reach */
                          : (int)((k->key >> 40) & 0xff) != s_home ? c * 0.6 - 200
                                   : k->safe * 0.06 + k->x * 0.004;
    if (all) score += Rand() % 24;
    if (score > best_score) { best_score = score; best = c; }
  }
  return best;
}

/* A goal leads back to the map; a door inside the level does not. */
static bool ReachesMap(void) {
  if (Dkc1BotRam16(0x0032) == 0x0c || Dkc1BotRam16(0x0032) == 0x0d) return true;
  const unsigned lives = Dkc1BotRam16(0x0575);
  for (int f = 0, out = 0; f < 900; f++) {
    RtlRunFrame(0);
    if (g_fail) return false;
    out = !Dkc1BotInLevel() && (g_ram[0x051a] & 15) == 15 ? out + 1 : 0;
    if (out > 40) return Dkc1BotRam16(0x0575) >= lives;
  }
  return false;
}

/* With 0 seconds: plays every run in the file and tells how it went. */
static int Check(const uint8_t *map, size_t map_size, const char *path, int entrance) {
  FILE *f = fopen(path, "r");
  if (!f) return 24;
  unsigned level, pad;
  int total, n, line = 0, good = 0;
  while (fscanf(f, "%x %d ", &level, &total) == 2) {
    if (line++ && !Dkc1BotEnterFromMap(map, map_size, entrance)) break;
    int at = 0, result = 0;
    while (fscanf(f, "%x.%d", &pad, &n) == 2) {
      for (int i = 0; i < n && !result; i++, at++) { RtlRunFrame(pad); result = Dkc1BotOutcome(); }
      if (fgetc(f) != ',') break;
    }
    if (result == 1 && at == total && ReachesMap()) good++;
    else fprintf(stderr, "[learn] %02x line %d BAD at %d of %d\n", entrance, line, at, total);
  }
  fclose(f);
  fprintf(stderr, "[learn] %02x check: %d of %d good\n", entrance, good, line);
  return good == line ? 0 : 1;
}

/* Other ways through: changes a known run a little here and there, plays on
 * with the rest of it, and keeps what still reaches the goal. Changes add up,
 * so the runs drift apart. Written as extra lines of the file. */
static int LoadRun(const char *path, uint16_t **pads) {
  FILE *f = fopen(path, "r");
  unsigned level, pad;
  int total, n, at = 0;
  if (!f || fscanf(f, "%x %d ", &level, &total) != 2 || total < 1 || total > 100000) { if (f) fclose(f); return 0; }
  *pads = calloc((size_t)total + 1, 2);
  while (at < total && fscanf(f, "%x.%d,", &pad, &n) == 2)
    for (int i = 0; i < n && at < total; i++) (*pads)[at++] = (uint16_t)pad;
  fclose(f);
  return at;
}
static void WriteLine(FILE *f, int entrance, const uint16_t *all, int total) {
  fprintf(f, "%x %d ", entrance, total);
  for (int i = 0; i < total;) {
    int k = i;
    while (k < total && all[k] == all[i]) k++;
    fprintf(f, "%x.%d%s", all[i], k - i, k < total ? "," : "\n");
    i = k;
  }
  fflush(f);
}
enum { kWays = 16, kSteps = 60, kLong = 60000 };
typedef struct Way { uint16_t *pads; int total; int16_t (*trail)[2]; } Way;

static void Trail(int16_t to[2]) {
  const int s = Leader();
  to[0] = (int16_t)Dkc1BotRam16(0x0b19 + s);
  to[1] = (int16_t)Dkc1BotRam16(0x0bc1 + s);
}
/* The share of the run in which two of them are visibly apart, 0-100. */
static int Difference(const Way *a, const Way *b) {
  const int n = a->total < b->total ? a->total : b->total;
  int apart = 0, all = 0;
  for (int i = 0; i < n; i += 10, all++)
    if (abs(a->trail[i][0] - b->trail[i][0]) + abs(a->trail[i][1] - b->trail[i][1]) > 28) apart++;
  return all ? apart * 100 / all : 0;
}

/* The way without its detours: wherever it comes back to a place, all in
 * between is left out. s_loose: such a way does not fit on its own, so it is
 * followed by place all the time. */
static bool s_loose;
static Way WithoutDetours(const Way *w) {
  enum { kSide = 20 };
  Way out = {.pads = malloc(kLong * 2), .trail = malloc(kLong * sizeof *out.trail)};
  int *last = malloc(sizeof(int) << 24);
  memset(last, 0xff, sizeof(int) << 24);
#define PLACE(i) ((unsigned)((uint16_t)w->trail[i][0] / kSide) << 12 | ((unsigned)((uint16_t)w->trail[i][1] / kSide) & 0xfff))
  for (int i = 0; i < w->total; i++) last[PLACE(i)] = i;
  for (int i = 0; i < w->total; i++) {
    const int to = last[PLACE(i)];
    if (to - i > 90) i = to;
    out.pads[out.total] = w->pads[i];
    memcpy(out.trail[out.total++], w->trail[i], sizeof *w->trail);
  }
#undef PLACE
  free(last);
  return out;
}

/* Runs pads[] from a point of the way w; *j is the place in w that fits where
 * the Kong is now. Returns the outcome, -1 once he is far off the way. */
static int Follow(const Way *w, int *j, int frames, uint16_t *pads, int16_t (*trail)[2],
                  int *n, int change_at, int kind, int len) {
  for (int f = 0; f < frames; f++) {
    if (*n + 400 >= kLong) return -1;
    uint16_t pad = *j < w->total ? w->pads[*j] : (uint16_t)(kRight | kY | (*n / 25 % 2 ? kB : 0));
    const int in = f - change_at;
    bool stay = false;
    if (change_at >= 0 && in >= 0 && in < len) {
      if (kind == 0) pad |= kB;                                    /* a jump more */
      else if (kind == 1) pad &= (uint16_t)~kB;                    /* or less */
      else if (kind == 2) { pad &= (uint16_t)~(kLeft | kRight); stay = in % 2; } /* a wait */
      else if (kind == 3) { pad = (uint16_t)((pad & ~(kB)) | (in % 14 < 9 ? kB : 0)); } /* hops */
      else { pad &= (uint16_t)~kY; stay = in % 4 == 0; }           /* walks */
    }
    RtlRunFrame(pad);
    pads[*n] = pad;
    Trail(trail[*n]);
    const int x = trail[*n][0], y = trail[*n][1];
    ++*n;
    if (!stay) ++*j;
    const int result = Dkc1BotOutcome();
    if (result) return result;
    if (((change_at >= 0 && in == len) || (s_loose && *n % 12 == 0)) && *j < w->total) { /* on from where w passed here */
      int best = *j, far = 1 << 30;
      for (int d = -45; d <= 45; d++) {
        const int k = *j + d;
        if (k < 1 || k >= w->total) continue;
        const int off = abs(w->trail[k][0] - x) * 2 + abs(w->trail[k][1] - y) + abs(d) / 4;
        if (off < far) { far = off; best = k; }
      }
      *j = best + 1;
    }
    if (*j < w->total && Dkc1BotInLevel() &&
        abs(w->trail[*j][0] - x) + abs(w->trail[*j][1] - y) > 260) return -1;
  }
  return 0;
}

int Dkc1BotVary(const uint8_t *map, size_t map_size, int entrance, int seconds,
                unsigned seed, const char *path) {
  s_rng = 0x9e3779b97f4a7c15ull ^ ((uint64_t)seed * 0x2545f4914f6cdd1dull);
  Way way[kWays] = {{0}};
  way[0].total = LoadRun(path, &way[0].pads);
  if (!way[0].total || way[0].total > kLong - 5000) return 24;
  if (!Dkc1BotEnterFromMap(map, map_size, entrance)) return 20;
  const size_t size = RtlSaveSnapshotToMemory(NULL, 0);
  enum { kStep = 50, kAhead = 110, kDeep = kLong / kStep + 2 };
  static struct { uint8_t *state; int n, j, fails; } at[kDeep];
  at[0].state = malloc(size);
  RtlSaveSnapshotToMemory(at[0].state, size);
  way[0].trail = calloc(kLong, sizeof *way[0].trail);
  for (int i = 0; i < way[0].total; i++) { RtlRunFrame(way[0].pads[i]); Trail(way[0].trail[i]); }
  if (Dkc1BotOutcome() != 1) return 25;
  const bool cut = getenv("DKC1_VARY_CUT") != NULL; /* look for quicker ones instead of different ones */
  Way direct = {0};
  if (cut) {
    s_loose = true;
    direct = WithoutDetours(&way[0]);
    fprintf(stderr, "[learn] %02x %d frames, %d without detours\n", entrance, way[0].total, direct.total);
  }
  const int spare = cut ? direct.total / 3 + 300 : way[0].total / 10 + 40;
  FILE *f = fopen(path, "a");
  int count = 1;
  unsigned tries = 0, finished = 0, alike = 0;
  const time_t end = time(NULL) + seconds;
  uint16_t *pads = malloc(kLong * 2);
  int16_t (*trail)[2] = malloc(kLong * sizeof *trail);
  /* A new way goes along the best one in short steps with a change in most of
   * them, looks ahead whether the Kong lives, and else goes back a bit. */
  while (count < kWays && time(NULL) < end) {
    const Way *ref = cut ? &direct : &way[0];
    int top = 0, result = 0, n = 0, deepest = 0, stuck = 0;
    at[0].n = at[0].j = at[0].fails = 0;
    const int wild = Range(35, 95); /* how much this one changes */
    const time_t give_up = time(NULL) + 5 + seconds / 3;
    while (time(NULL) < end && time(NULL) < give_up) {
      tries++;
      n = at[top].n;
      int j = at[top].j;
      RtlLoadSnapshotFromMemory(at[top].state, size);
      const bool change = at[top].fails < 12 && Range(0, 99) < wild;
      const int late = n - j;
      int kind = Range(0, 4);
      if (late > spare * (j + 600) / (ref->total + 600) && (kind == 2 || kind == 4)) kind = Range(0, 1);
      result = Follow(ref, &j, kStep, pads, trail, &n, change ? Range(0, 15) : -1, kind, Range(4, 30));
      if (!result) {
        const int n2 = n, j2 = j;
        uint8_t *next = at[top + 1].state;
        if (!next) next = at[top + 1].state = malloc(size);
        RtlSaveSnapshotToMemory(next, size);
        result = Follow(ref, &j, kAhead, pads, trail, &n, -1, 0, 0);
        if (!result) {
          if (n2 - j2 <= spare + 20 && top + 2 < kDeep) {
            top++;
            if (top > deepest) deepest = top, stuck = 0;
            at[top].n = n2; at[top].j = j2; at[top].fails = 0;
            continue;
          }
          result = -1;
        }
      }
      if (result == 1) break;
      if (++at[top].fails > 16) {
        top -= Range(1, 4 + ++stuck * 2);
        if (top < 0) top = 0;
        at[top].fails = at[top].fails / 2 + 1;
      }
    }
    if (result != 1) {
      if (getenv("DKC1_VARY_LOG")) fprintf(stderr, "[learn] %02x stuck: step %d of %d, late %d of %d, wild %d\n", entrance, deepest, ref->total / kStep, at[top].n - at[top].j, spare, wild);
      continue;
    }
    finished++;
    Way w = {.pads = pads, .total = n, .trail = trail};
    int near = 100;
    for (int o = 0; o < count; o++) { const int d = Difference(&w, &way[o]); if (d < near) near = d; }
    if (cut ? n >= way[0].total : near < 35) { alike++; continue; }
    /* once more from the start, to be sure */
    RtlLoadSnapshotFromMemory(at[0].state, size);
    int i = 0;
    result = 0;
    for (; i < n && !result; i++) { RtlRunFrame(pads[i]); result = Dkc1BotOutcome(); }
    if (result != 1 || i != n || !ReachesMap()) continue;
    WriteLine(f, entrance, pads, n);
    if (cut) {
      fprintf(stderr, "[learn] %02x now %d frames\n", entrance, n);
      memcpy(way[0].pads, pads, (size_t)n * 2);
      memcpy(way[0].trail, trail, (size_t)n * sizeof *trail);
      way[0].total = n;
      free(direct.pads);
      free(direct.trail);
      direct = WithoutDetours(&way[0]);
      continue;
    }
    way[count].pads = NULL;
    way[count].total = n;
    way[count].trail = trail;
    count++;
    trail = malloc(kLong * sizeof *trail);
  }
  fclose(f);
  fprintf(stderr, "[learn] %02x ways %d of %d, %d frames, %u tries, %u finished, %u too alike\n", entrance, count, kWays, way[0].total, tries, finished, alike);
  return 0;
}

/* A place counts once the Kong has lived on for a while after it: the way
 * down into a pit is no place to go on from. */
enum { kLiveOn = 48, kPending = 40 };
typedef struct Pending { uint64_t key; int at, x, y, hits, safe; bool blinking; uint8_t *state; size_t kept; } Pending;

int Dkc1BotLearn(const uint8_t *map, size_t map_size, int entrance, int seconds,
                 unsigned seed, const char *out) {
  s_rng = 0x9e3779b97f4a7c15ull ^ ((uint64_t)seed * 0x2545f4914f6cdd1dull);
  s_nodes = malloc(sizeof *s_nodes * kMaxNodes);
  s_cells = calloc(kMaxCells, sizeof *s_cells);
  s_table = malloc(sizeof *s_table * kTable);
  memset(s_table, 0xff, sizeof *s_table * kTable);
  if (!Dkc1BotEnterFromMap(map, map_size, entrance)) { fprintf(stderr, "[learn] cannot enter\n"); return 20; }
  if (seconds <= 0) return Check(map, map_size, out, entrance);
  s_state_size = RtlSaveSnapshotToMemory(NULL, 0);
  const bool water = entrance == 0xbf || entrance == 0xde || entrance == 0x3e || entrance == 0x22;
  s_calm = water;
  s_tall = water || entrance == 0x6d || entrance == 0x18;
  int x, y, hits, best_x = 0, finish = 1 << 30, low = 0;
  s_arena = Dkc1BotRam16(0x0032) == 0x0c || Dkc1BotRam16(0x0032) == 0x0d;
  s_home = (int)(Dkc1BotRam16(0x003e) & 0xff);
  if (getenv("DKC1_LEARN_GOAL")) sscanf(getenv("DKC1_LEARN_GOAL"), "%d,%d", &s_goal_x, &s_goal_y);
  /* DKC1_LEARN_ALONG=<file> looks for a quicker run along the one in it */
  const char *along = getenv("DKC1_LEARN_ALONG");
  Way known = {0};
  if (along && (known.total = LoadRun(along, &known.pads)) > 0) {
    uint8_t *begin = malloc(s_state_size);
    RtlSaveSnapshotToMemory(begin, s_state_size);
    known.trail = malloc((size_t)known.total * sizeof *known.trail);
    for (int i = 0; i < known.total; i++) { RtlRunFrame(known.pads[i]); Trail(known.trail[i]); }
    RtlLoadSnapshotFromMemory(begin, s_state_size);
    free(begin);
    const Way direct = WithoutDetours(&known);
    s_along = malloc(sizeof *s_along << 24);
    memset(s_along, 0xff, sizeof *s_along << 24);
    for (int i = 0; i < direct.total; i++)
      for (int dx = -2; dx <= 2; dx++)
        for (int dy = -2; dy <= 2; dy++) {
          const int px = ((uint16_t)direct.trail[i][0] >> 5) + dx, py = (direct.trail[i][1] >> 5) + dy;
          int *a = &s_along[(unsigned)(px & 0xfff) << 12 | (unsigned)(py & 0xfff)];
          if (*a < 0 || (!dx && !dy)) *a = i;
        }
    fprintf(stderr, "[learn] %02x along %d frames of %d\n", entrance, direct.total, known.total);
    finish = known.total;
  }
  /* DKC1_LEARN_FROM=<file>:<frame> goes on from there in a run already known */
  uint16_t *lead = NULL;
  int lead_in = 0, lead_along = 0;
  const char *lead_from = getenv("DKC1_LEARN_FROM");
  if (lead_from && strrchr(lead_from, ':')) {
    char name[512];
    snprintf(name, sizeof name, "%.*s", (int)(strrchr(lead_from, ':') - lead_from), lead_from);
    lead_in = LoadRun(name, &lead);
    const int upto = atoi(strrchr(lead_from, ':') + 1);
    if (upto < lead_in) lead_in = upto;
    for (int i = 0, was = 0; i < lead_in; i++) {
      RtlRunFrame(lead[i]);
      if (s_along) {
        int16_t at[2];
        Trail(at);
        const int a = s_along[(unsigned)((uint16_t)at[0] >> 5 & 0xfff) << 12 | (unsigned)((uint16_t)at[1] >> 5 & 0xfff)];
        if (a >= 0 && a < lead_along + 300) lead_along = a;
      }
      WatchBoss();
      if (s_landed != was) fprintf(stderr, "[learn] hit %d at %d\n", was = s_landed, i);
    }
  }
  s_cells[0] = (Cell){.key = KeyNow(lead_in, &x, &y, &hits), .node = AddNode(-1, lead, lead_in), .x = x, .y = y, .hits = hits};
  s_cells[0].blinking = s_blinking;
  s_cells[0].along = lead_along;
  s_cells[0].safe = s_cells[0].x;
  s_first = malloc(s_state_size);
  s_whole = malloc(s_state_size);
  RtlSaveSnapshotToMemory(s_first, s_state_size);
  s_cells[0].state = Pack(NULL, &s_cells[0].kept);
  *Slot(s_cells[0].key) = 0;
  s_cell_count = 1;
  s_soonest = malloc(sizeof *s_soonest << 24);
  for (int i = 0; i < 1 << 24; i++) s_soonest[i] = 1 << 28;
  s_soonest[s_cells[0].key & 0xffffff] = lead_in;
  const bool one_hit = getenv("DKC1_LEARN_HIT") != NULL;
  const int first_hits = s_landed;
  const time_t end = time(NULL) + seconds;
  time_t said = time(NULL);
  uint64_t ran = 0;
  unsigned rolls = 0;
  static uint16_t in[4096];
  static Pending pend[kPending];
  const size_t memory_cap = (size_t)2900 << 20;
  while (time(NULL) < end) {
    const int c = Pick();
    Cell *from = &s_cells[c];
    from->visits++;
    if (*Tried(from) < 60000) ++*Tried(from);
    rolls++;
    if (!Unpack(from->state)) return 21;
    int base = from->node, count = 0, first = 0, last = 0; /* pending ones: first..last */
    int along_now = from->along, put = 0;                                             /* inputs up to base */
    for (int i = 0; i < kPending; i++) { free(pend[i].state); s_memory -= pend[i].state ? pend[i].kept : 0; pend[i] = (Pending){0}; }
    int safe = from->safe, level_for = 0, was_y = from->y;
    const int start = s_nodes[base].frames;
    s_landed = from->hits < 0 ? 0 : from->hits;
    s_blinking = from->blinking;
    Mind mind = {.water = water || (s_tall && rolls % 3 == 0), .climb = s_tall && !water && rolls % 3 == 1, .wait = Range(0, 40)};
    if (!mind.water && from->hits < 0 && Rand() % 100 < 35) mind.still = Range(4, 150);
    const int length = Range(40, from->hits >= 0 ? 240 : 150) + kLiveOn + mind.still;
    for (int f = 0; f < length && start + f < finish - 1; f++) {
      const uint16_t pad = Think(&mind);
      in[count++] = pad;
      RtlRunFrame(pad);
      WatchBoss();
      ran++;
      if (g_fail) return 22;
      const int result = Dkc1BotOutcome();
      if (result == 2 || (!result && !Dkc1BotInLevel() && f > 400)) break;
      if (result == 1) {
        const int n = AddNode(base, in + put, count - put);
        if (n >= 0 && s_nodes[n].frames < finish && ReachesMap()) {
          finish = s_nodes[n].frames;
          Write(out, entrance, n);
          fprintf(stderr, "[learn] %02x finished in %d frames (%.1f s) after %u tries\n", entrance, finish, finish / 60.0, rolls);
        }
        break;
      }
      if (one_hit && s_landed > first_hits && s_blinking) { /* only as far as the next hit */
        const int n = AddNode(base, in + put, count - put);
        if (n >= 0) {
          finish = s_nodes[n].frames;
          Write(out, entrance, n);
          fprintf(stderr, "[learn] %02x hit %d after %d frames\n", entrance, s_landed, finish);
        }
        break;
      }
      if (f % 3 != 2 || !Dkc1BotInLevel() || (g_ram[0x051a] & 15) != 15) continue;
      const uint64_t key = KeyNow(start + f + 1, &x, &y, &hits);
      level_for = abs(y - was_y) <= 4 ? level_for + 1 : 0;
      was_y = y;
      if (level_for > 5) safe = x;
      if (y < -20 && !s_tall) continue; /* on the way down out of the level */
      const int *seen = Slot(key);
      if (*seen < 0 ? s_cell_count >= kMaxCells || s_memory > memory_cap
                    : start + count >= s_nodes[s_cells[*seen].node].frames - 2) goto old;
      if (last - first < kPending) {
        Pending *p = &pend[last++ % kPending];
        *p = (Pending){.key = key, .at = count, .x = x, .y = y, .hits = hits, .safe = safe, .blinking = s_blinking, .state = NULL};
        p->state = Pack(NULL, &p->kept);
      }
    old:
      while (first < last && pend[first % kPending].at + kLiveOn <= count) {
        Pending *p = &pend[first++ % kPending];
        int *slot = Slot(p->key);
        Cell *k;
        if (*slot < 0) {
          if (s_cell_count >= kMaxCells) continue;
          *slot = s_cell_count;
          k = &s_cells[s_cell_count++];
          k->key = p->key;
        } else {
          k = &s_cells[*slot];
          if (start + p->at >= s_nodes[k->node].frames - 2) continue;
          s_memory -= k->kept;
          free(k->state);
        }
        const int n = AddNode(base, in + put, p->at - put);
        if (n < 0) return 23;
        k->blinking = p->blinking;
        k->node = n; k->along = s_along && s_along[p->key & 0xffffff] >= 0 &&
                           s_along[p->key & 0xffffff] < along_now + 300 /* not through a wall */ ? s_along[p->key & 0xffffff] : along_now;
        along_now = k->along;
        k->x = p->x; k->y = p->y; k->hits = p->hits; k->safe = p->safe; k->visits = 0; k->born = rolls;
        k->state = p->state;
        k->kept = p->kept;
        p->state = NULL;
        if (start + p->at < s_soonest[p->key & 0xffffff]) s_soonest[p->key & 0xffffff] = start + p->at;
        base = n;
        put = p->at;
        if (p->safe > best_x && (int)((p->key >> 40) & 0xff) == s_home) best_x = p->safe;
      }
      if (hits > low) low = hits;
    }
    if (time(NULL) - said >= 20) {
      said = time(NULL);
      fprintf(stderr, "[learn] %02x %u tries, %d places, x %d, boss %d, %llu frames, %zu MB\n", entrance, rolls, s_cell_count, best_x, low,
              (unsigned long long)ran, s_memory >> 20);
    }
  }
  if (getenv("DKC1_LEARN_MAP")) { /* every place it reached: area x y frames safe visits */
    FILE *m = fopen(getenv("DKC1_LEARN_MAP"), "w");
    for (int i = 0; m && i < s_cell_count; i++)
      fprintf(m, "%02x %d %d %d %d %u %d\n", (unsigned)(s_cells[i].key >> 40) & 0xff, s_cells[i].x, s_cells[i].y,
              s_nodes[s_cells[i].node].frames, s_cells[i].safe, s_cells[i].visits, (int)(s_cells[i].key >> 28 & 7));
    if (m) fclose(m);
  }
  if ((finish == 1 << 30 || (known.total && finish == known.total)) && getenv("DKC1_LEARN_FAR")) { /* the run to the place reached last */
    int far = 0;
    for (int i = 0; i < s_cell_count; i++)
      if (s_along ? s_cells[i].along * 4 - s_nodes[s_cells[i].node].frames > s_cells[far].along * 4 - s_nodes[s_cells[far].node].frames : s_goal_x >= 0 ? abs(s_cells[i].x - s_goal_x) + abs(s_cells[i].y - s_goal_y) * (s_tall ? 2.0 : 0.5) < abs(s_cells[far].x - s_goal_x) + abs(s_cells[far].y - s_goal_y) * (s_tall ? 2.0 : 0.5) : s_home == 0x30 ? s_cells[i].x + (int)(s_cells[i].key >> 28 & 15) * 200 >= s_cells[far].x + (int)(s_cells[far].key >> 28 & 15) * 200 : s_tall ? s_soonest[s_cells[i].key & 0xffffff] >= s_soonest[s_cells[far].key & 0xffffff] : s_cells[i].safe > s_cells[far].safe) far = i;
    Write(getenv("DKC1_LEARN_FAR"), entrance, s_cells[far].node);
    fprintf(stderr, "[learn] %02x far end: along %d, %d frames\n", entrance, s_cells[far].along, s_nodes[s_cells[far].node].frames);
  }
  if ((finish == 1 << 30 || (known.total && finish == known.total)) && getenv("DKC1_VARY_LOG")) { /* where it got stuck */
    int far = 0;
    for (int i = 0; i < s_cell_count; i++)
      if ((int)((s_cells[i].key >> 40) & 0xff) == s_home && (s_tall ? s_soonest[s_cells[i].key & 0xffffff] >= s_soonest[s_cells[far].key & 0xffffff] : s_cells[i].safe >= s_cells[far].safe)) far = i;
    if (Unpack(s_cells[far].state)) RtlSaveSnapshot(getenv("DKC1_VARY_LOG"));
  }
  fprintf(stderr, "[learn] %02x end: %s %d, x %d, boss %d, %d places, %llu frames\n", entrance, finish < 1 << 30 ? "FINISH" : "none", finish < 1 << 30 ? finish : 0, best_x, low, s_cell_count, (unsigned long long)ran);
  return finish < 1 << 30 ? 0 : 1;
}
