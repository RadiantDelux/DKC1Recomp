#include "dkc1_bots.h"

#include "dkc1_bot_search.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define MakeDir(p) _mkdir(p)
#define ChangeDir(p) _chdir(p)
#else
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#define MakeDir(p) mkdir(p, 0755)
#define ChangeDir(p) chdir(p)
#endif

#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "dkc1_game.h"
#include "dkc1_mods.h"
#include "dkc1_net.h"
#include "dkc1_screens.h"
#include "dkc1_video.h"
#include "verified_rom.h"

enum { kMaxBots = kDkc1NetMaxPlayers - 1 };

/* The player's side -------------------------------------------------------- */

static char s_rom_path[4096];
void Dkc1BotsSetRom(const char *path) { snprintf(s_rom_path, sizeof s_rom_path, "%s", path); }

#ifdef _WIN32
static HANDLE s_bots[kMaxBots], s_job;
static bool Alive(int i) {
  if (!s_bots[i]) return false;
  if (WaitForSingleObject(s_bots[i], 0) == WAIT_TIMEOUT) return true;
  CloseHandle(s_bots[i]);
  s_bots[i] = NULL;
  return false;
}
static void Stop(int i) {
  if (!Alive(i)) return;
  TerminateProcess(s_bots[i], 0);
  CloseHandle(s_bots[i]);
  s_bots[i] = NULL;
}
static void Start(int i, const char *where, int owner) {
  if (!s_job) { /* closes with us, whatever happens, and takes them along */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {0};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    s_job = CreateJobObjectA(NULL, NULL);
    SetInformationJobObject(s_job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
  }
  char exe[MAX_PATH], line[MAX_PATH + sizeof s_rom_path + 64];
  const DWORD n = GetModuleFileNameA(NULL, exe, sizeof exe);
  if (!n || n >= sizeof exe) return;
  snprintf(line, sizeof line, "\"%s\" \"%s\" --bot %d %s %d", exe, s_rom_path, i + 1, where, owner);
  STARTUPINFOA info = {.cb = sizeof info};
  PROCESS_INFORMATION made;
  if (!CreateProcessA(exe, line, NULL, NULL, FALSE,
                      CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, NULL,
                      NULL, &info, &made))
    return;
  AssignProcessToJobObject(s_job, made.hProcess);
  ResumeThread(made.hThread);
  CloseHandle(made.hThread);
  s_bots[i] = made.hProcess;
}
#else
static pid_t s_bots[kMaxBots];
static bool Alive(int i) {
  if (!s_bots[i]) return false;
  if (waitpid(s_bots[i], NULL, WNOHANG) == 0) return true;
  s_bots[i] = 0;
  return false;
}
static void Stop(int i) {
  if (!Alive(i)) return;
  kill(s_bots[i], SIGKILL);
  waitpid(s_bots[i], NULL, 0);
  s_bots[i] = 0;
}
static void Start(int i, const char *where, int owner) {
  char exe[PATH_MAX] = "", number[16], whose[16];
#ifdef __linux__
  const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
  if (n <= 0) return;
  exe[n] = 0;
#else
  return; /* the macOS bundle cannot start copies of itself this way */
#endif
  snprintf(number, sizeof number, "%d", i + 1);
  snprintf(whose, sizeof whose, "%d", owner);
  const pid_t pid = fork();
  if (pid == 0) {
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
    if (nice(5) < 0) {}
    for (int fd = 3; fd < 256; fd++) close(fd);
    execl(exe, exe, s_rom_path, "--bot", number, where, whose, (char *)NULL);
    _exit(127);
  }
  if (pid > 0) s_bots[i] = pid;
}
#endif

int Dkc1BotsSet(int count, const char *where, int owner) {
  static char s_where[64];
  if (count > kMaxBots) count = kMaxBots;
  int running = 0;
  if (count < 0) { /* only asks */
    for (int i = 0; i < kMaxBots; i++) running += Alive(i);
    return running;
  }
  if (!where) where = "";
  const bool moved = strcmp(s_where, where) != 0;
  for (int i = 0; i < kMaxBots; i++) {
    if (i >= count || moved) Stop(i);
    if (i >= count || !s_rom_path[0]) continue;
    if (!Alive(i)) Start(i, where, owner);
    if (Alive(i)) running++;
  }
  snprintf(s_where, sizeof s_where, "%s", where);
  return running;
}

/* The AI player's side ------------------------------------------------------ */

enum { kPadStart = 0x0008, kMap = 0x0016, kBootFrames = 6000, kOutFrames = 100 };
static uint16_t s_level = kMap;  /* the entrance it plays next */
static bool s_leave;             /* the brain wants to go there now */

static void PlayStop(void);
static void EnterLevel(int entrance, bool now) {
  PlayStop();
  s_level = (uint16_t)entrance;
  if (now) s_leave = true;
}

/* A run found in advance (dkc1_bot_search.c), played back button by button.
 * The game is frame-exact from the map on, so the same buttons always do the
 * same. speed below 1 waits now and then, above 1 it plays a
 * second frame at times; entering and leaving go quicker for everyone. A slip loses the Kong for real: it is
 * only made where the game, played ahead unseen, shows that it does. Then it
 * is the start of the level again, or its middle once that was reached. */
enum { kFree, kEnter, kWait, kRun, kSlip, kEnd, kDone, kFailed };
static struct {
  int phase, entrance;
  uint16_t *pads;
  int total, at, frames, out;
  double speed, slips, carry; /* slips: per minute */
  bool go, retried, owed; /* owed: a slip is due as soon as one would work */
  uint8_t *start, *half, *here; /* snapshots: first frame, middle, before a slip */
  size_t size;
  int half_at;  /* 0: not there yet */
  int no_slip;  /* frames until one is tried again */
  int lives;
} s_play;

static void PlayRun(int entrance, const char *run, double speed, double slips) {
  free(s_play.pads);
  s_play.pads = NULL;
  s_play.total = 0;
  size_t room = 0;
  for (const char *c = run; c && *c;) { /* "<hex pad>.<frames>,..." */
    char *next;
    const unsigned pad = (unsigned)strtoul(c, &next, 16);
    if (*next != '.') break;
    const long n = strtol(next + 1, &next, 10);
    if (n < 1 || n > 36000 || s_play.total + n > 60 * 60 * 20) break;
    if ((size_t)(s_play.total + n) > room) {
      room = (size_t)(s_play.total + n) * 2;
      uint16_t *more = realloc(s_play.pads, room * sizeof *more);
      if (!more) break;
      s_play.pads = more;
    }
    for (long i = 0; i < n; i++) s_play.pads[s_play.total++] = (uint16_t)(pad & 0xfff);
    c = *next == ',' ? next + 1 : next + strlen(next);
  }
  s_play.entrance = entrance;
  s_play.speed = speed < 0.2 ? 0.2 : speed > 1.5 ? 1.5 : speed;
  s_play.slips = slips;
  s_play.phase = kEnter;
  s_play.at = s_play.frames = s_play.out = 0;
  s_play.go = s_play.retried = false;
  s_play.half_at = 0;
  s_play.no_slip = 180;
}
static void PlayGo(void) { s_play.go = true; }
static const char *PlayStatus(int *at, int *total) {
  static const char *const kNames[] = {"free", "enter", "wait", "run", "slip", "end", "done", "failed"};
  *at = s_play.at;
  *total = s_play.total;
  return kNames[s_play.phase];
}

static unsigned Ram16(uint32_t a) { return g_ram[a] | (unsigned)g_ram[a + 1] << 8; }
static bool InLevel(void) { return g_ram[0x00d5] != 0; }
static int Brightness(void) { return g_ram[0x051a] & 0x0f; }

/* From power-on through the title and the file select to the world map of a
 * new game, as the start menu's scene does it (dkc1_title_scene.c). */
static uint8_t *BootToMap(size_t *size) {
  int settled = 0;
  for (int f = 0; f < kBootFrames; f++) {
    const bool there = Ram16(0x003e) == kMap && !InLevel();
    RtlRunFrame(!there && f % 36 < 6 ? kPadStart : 0);
    if (g_fail) return NULL;
    settled = there && Brightness() == 15 ? settled + 1 : 0;
    if (settled < 90) continue;
    *size = RtlSaveSnapshotToMemory(NULL, 0);
    uint8_t *map = *size ? malloc(*size) : NULL;
    if (map && RtlSaveSnapshotToMemory(map, *size) == *size) return map;
    free(map);
    return NULL;
  }
  return NULL;
}

unsigned Dkc1BotRam16(uint32_t a) { return Ram16(a); }
bool Dkc1BotInLevel(void) { return InLevel(); }

int Dkc1BotBossHits(void) {
  for (uint32_t slot = 0x06; slot <= 0x32; slot += 2)
    if (Ram16(0x0d45 + slot) == 0x70) return (int)(Ram16(0x14f9 + slot) & 0xff);
  return -1;
}

int Dkc1BotOutcome(void) {
  const unsigned type = Ram16(0x0032), end = g_ram[0x1929];
  if (!InLevel()) return 0;
  if ((type == 0x0c || type == 0x0d) && Ram16(0x1e2b) == 1) return 1;
  if (end == 1 && Brightness() < 15) return 1;
  const unsigned slot = Ram16(0x056f) == 2 ? 4 : 2, anim = Ram16(0x10d1 + slot);
  if (end == 3 || anim == 0x10 || anim == 0x78) return 2;
  return anim == 0x6d && Brightness() < 15 && !end ? 1 : 0; /* the cart rolls out */
}

/* The pad on the way in, by frames since the map was loaded. */
static uint32_t EnterPad(int frame, bool fading) {
  return !fading && frame % 38 < 8 && frame > 40 ? kPadStart : 0;
}
static void SwapEntrance(int entrance) {
  g_ram[0x003e] = (uint8_t)entrance;
  g_ram[0x003f] = (uint8_t)(entrance >> 8);
}

bool Dkc1BotEnterFromMap(const uint8_t *map, size_t map_size, int entrance) {
  if (!RtlLoadSnapshotFromMemory(map, map_size)) return false;
  g_ram[0x0579] |= 1; /* both Kongs */
  bool fading = false;
  for (int f = 0; f < 2400; f++) {
    const int was = Brightness();
    RtlRunFrame(EnterPad(f, fading));
    if (g_fail) return false;
    if (!fading && !InLevel() && was == 15 && Brightness() < 15) {
      SwapEntrance(entrance);
      fading = true;
    }
    if (InLevel() && Brightness() == 15) return true;
  }
  return false;
}

bool Dkc1BotRequested(int argc, char **argv) {
  return (argc == 6 && strcmp(argv[2], "--bot") == 0) ||
         (argc == 7 && (strcmp(argv[2], "--learn") == 0 || strcmp(argv[2], "--vary") == 0));
}

static void PlayStop(void) {
  if (s_play.phase != kFree) s_leave = true; /* back to where the brain plays */
  s_play.phase = kFree;
}

static bool Keep(uint8_t **to) {
  if (!s_play.size) s_play.size = RtlSaveSnapshotToMemory(NULL, 0);
  if (!*to) *to = malloc(s_play.size);
  return *to && RtlSaveSnapshotToMemory(*to, s_play.size) == s_play.size;
}
static bool Back(const uint8_t *from) {
  const bool ok = from && RtlLoadSnapshotFromMemory(from, s_play.size);
  Dkc1ModsNewSession();
  return ok;
}
/* The pads of a slip: the run goes on, but it does not jump. */
static uint32_t SlipPad(int frame) {
  return frame < 150 ? s_play.pads[(s_play.at + frame) % s_play.total] & ~0x0001u : 0;
}
static bool SlipWouldKill(void) {
  if (!Keep(&s_play.here)) return false;
  bool lost = false;
  for (int f = 0; f < 200 && !lost && !g_fail; f++) {
    RtlRunFrame(SlipPad(f));
    if (!InLevel()) break;
    lost = Dkc1BotOutcome() == 2;
  }
  return RtlLoadSnapshotFromMemory(s_play.here, s_play.size) && lost;
}
/* Lost: one life less, and back to the middle or the start. */
static bool Again(void) {
  if (--s_play.lives < 1) { /* that was the last one: a new game begins */
    s_play.lives = 5;
    s_play.half_at = 0;
  }
  if (!Back(s_play.half_at ? s_play.half : s_play.start)) return false;
  s_play.at = s_play.half_at;
  g_ram[0x0575] = g_ram[0x0577] = (uint8_t)s_play.lives;
  s_play.phase = kRun;
  s_play.frames = s_play.at;
  s_play.no_slip = 240;
  return true;
}
static double Chance(void) { return (double)rand() / ((double)RAND_MAX + 1); }

/* One frame of a run. False on a failure of the game itself. */
static bool PlayFrame(const uint8_t *map, size_t map_size) {
  static bool fading;
  uint32_t pad = 0;
  if (s_play.phase == kEnter) {
    if (s_play.frames == 0) {
      if (!RtlLoadSnapshotFromMemory(map, map_size)) return false;
      Dkc1ModsNewSession();
      g_ram[0x0579] |= 1;
      fading = false;
    }
    pad = EnterPad(s_play.frames, fading);
  } else if (s_play.phase == kWait && s_play.go) {
    if (!Back(s_play.start)) return false;
    s_play.phase = kRun;
    s_play.at = 0;
    if (s_play.lives) g_ram[0x0575] = g_ram[0x0577] = (uint8_t)s_play.lives;
    else s_play.lives = 5;
  }
  if (s_play.phase == kRun && s_play.at < s_play.total) pad = s_play.pads[s_play.at++];
  if (s_play.phase == kSlip) pad = SlipPad(s_play.frames);
  const int was = Brightness();
  RtlRunFrame(pad);
  if (g_fail || !Dkc1LastLleResult()) return false;
  s_play.frames++;
  switch (s_play.phase) {
    case kEnter:
      if (!fading && !InLevel() && was == 15 && Brightness() < 15) {
        SwapEntrance(s_play.entrance);
        fading = true;
      }
      if (InLevel() && Brightness() == 15) {
        s_play.phase = Keep(&s_play.start) ? kWait : kFailed;
        s_play.frames = 0;
      } else if (s_play.frames > 2400) {
        s_play.phase = kFailed;
      }
      break;
    case kRun: {
      const int end = Dkc1BotOutcome();
      if (end == 1) { s_play.phase = kEnd; s_play.frames = s_play.out = 0; break; }
      if (end == 2 || (s_play.at >= s_play.total && s_play.frames++ > s_play.total + 400)) {
        /* not what the search saw: once more from the start, then the brain */
        if (s_play.retried || !Back(s_play.start)) { s_play.phase = kFailed; break; }
        s_play.retried = true;
        s_play.at = s_play.half_at = 0;
        break;
      }
      if (!s_play.half_at && s_play.total > 1200 && s_play.at >= s_play.total / 2 &&
          Keep(&s_play.half))
        s_play.half_at = s_play.at;
      if (s_play.no_slip > 0) s_play.no_slip--;
      else if (s_play.at + 200 < s_play.total && Chance() < s_play.slips / 3600.0) {
        if (SlipWouldKill()) {
          s_play.phase = kSlip;
          s_play.frames = s_play.out = 0;
        } else {
          s_play.no_slip = 20;
          s_play.owed = true;
        }
      } else if (s_play.owed && s_play.at + 200 < s_play.total) {
        s_play.no_slip = 20;
        if (SlipWouldKill()) {
          s_play.phase = kSlip;
          s_play.frames = s_play.out = 0;
          s_play.owed = false;
        }
      }
      break;
    }
    case kSlip: /* until the Kong is lost and the map shows */
      s_play.out = InLevel() ? 0 : s_play.out + 1;
      if ((s_play.out > 50 || s_play.frames > 900) && !Again()) s_play.phase = kFailed;
      break;
    case kEnd:
      s_play.out = InLevel() ? 0 : s_play.out + 1;
      if (s_play.out > 60 || s_play.frames > 600) s_play.phase = kDone;
      break;
    default:
      break;
  }
  return true;
}

int Dkc1BotMain(int argc, char **argv) {
  static const char *const kNames[kMaxBots] = {
      "AI Beto", "AI Carla", "AI Diego", "AI Elena", "AI Franco", "AI Gina", "AI Hugo",
      "AI Ines", "AI Jorge", "AI Kira", "AI Luis", "AI Maria", "AI Nico", "AI Olga", "AI Pablo"};
  const bool learn = argc == 7;
  const int number = learn ? 1 : atoi(argv[3]), owner = learn ? 1 : atoi(argv[5]);
  if (number < 1 || number > kMaxBots || owner < 1 || owner > kDkc1NetMaxPlayers) return 2;
  if (SDL_Init(SDL_INIT_TIMER) != 0) return 3;
  char error[192];
  size_t rom_size = 0;
  uint8_t *rom = Dkc1ReadVerifiedRom(argv[1], &rom_size, error, sizeof error);
  if (!rom) return 4;

  static char base[1024], own[1100], user_mods[1100], bundled[1100];
  const char *set = getenv("DKC1_USER_DIR");
  char *pref = set && *set ? SDL_strdup(set) : SDL_GetPrefPath("Flat2VR", "DKC1Recomp");
  snprintf(base, sizeof base, "%s", pref ? pref : ".");
  SDL_free(pref);
  snprintf(user_mods, sizeof user_mods, "%s/mods", base);
  char *exe_dir = SDL_GetBasePath();
  snprintf(bundled, sizeof bundled, "%smods", exe_dir ? exe_dir : "./");
  SDL_free(exe_dir);
  /* A folder of its own: what it learns, and any log, stays apart. */
  snprintf(own, sizeof own, "%s/ai-players", base);
  MakeDir(own);
  snprintf(own, sizeof own, "%s/ai-players/%d", base, number);
  MakeDir(own);
  if (!learn && ChangeDir(own) != 0) return 5;

  Dkc1VideoSetAspect(kDkc1VideoAspectNative);
  Dkc1VideoSetRom(rom, rom_size);
  RtlRegisterGame(Dkc1GameInfo());
  if (!SnesInit(rom, (int)rom_size)) return 6;
  static uint8_t pixels[kDkc1VideoNativeWidth * kDkc1VideoHeight * 4];
  Dkc1BeginDrawing(pixels, kDkc1VideoNativeWidth * 4);
  size_t map_size = 0;
  uint8_t *map = BootToMap(&map_size);
  if (!map) return 7;
  if (learn)
    return (strcmp(argv[2], "--vary") == 0 ? Dkc1BotVary : Dkc1BotLearn)(map, map_size, (int)strtol(argv[3], NULL, 16), atoi(argv[4]),
                        (unsigned)atoi(argv[5]), argv[6]);

  Dkc1ModsConfig mods = {0};
  mods.mod_dirs[0] = user_mods;
  mods.mod_dirs[1] = bundled;
  mods.mod_dir_count = 2;
  mods.user_dir = own;
  mods.enable_override = "ai-players";
  mods.rom = rom;
  mods.rom_size = rom_size;
  mods.bot_number = number;
  mods.bot_owner = owner;
  mods.bot_enter = EnterLevel;
  mods.bot_play = PlayRun;
  mods.bot_go = PlayGo;
  mods.bot_status = PlayStatus;
  srand((unsigned)time(NULL) * 31u + (unsigned)number);
  Dkc1ModsInit(&mods);
  if (!Dkc1NetJoin(argv[4], kNames[number - 1], error, sizeof error)) return 8;

  const double hz = (double)SDL_GetPerformanceFrequency();
  double due = (double)SDL_GetPerformanceCounter();
  bool entering = true, fading = false;
  int frames = 0, out = 0;
  bool was_in = false;
  int tries = 25;
  for (;;) {
    was_in |= Dkc1NetGetMode() == kDkc1NetConnected;
    if (Dkc1NetGetMode() == kDkc1NetOff) {
      /* the session is over: so are we; but a place may only get free soon */
      if (was_in || --tries < 0) break;
      SDL_Delay(1000);
      if (!Dkc1NetJoin(argv[4], kNames[number - 1], error, sizeof error)) return 8;
    }
    if (s_play.phase != kFree && s_play.phase != kFailed) {
      s_play.carry += s_play.phase == kRun || s_play.phase == kSlip ? s_play.speed
                      : s_play.phase == kEnd || s_play.phase == kEnter ? 2.5 : 1.0;
      if (s_play.carry >= 1.0) {
        const int phase = s_play.phase;
        while (s_play.carry >= 1.0) {
          s_play.carry -= 1.0;
          if (!PlayFrame(map, map_size)) return 11;
          if (s_play.phase != phase) s_play.carry = 0;
        }
        Dkc1ModsAfterFrame(); /* once in a tick, so that the mods' clock is right */
      } else {
        Dkc1ModsBotIdle();
      }
      entering = false;
      out = 0;
      goto shown;
    }
    uint32_t input = 0;
    const int was = Brightness();
    if (entering) input = !fading && frames % 38 < 8 && frames > 40 ? kPadStart : 0;
    else Dkc1ModsBeforeFrame(&input);
    RtlRunFrame(input);
    if (g_fail || !Dkc1LastLleResult()) return 9;
    Dkc1ModsAfterFrame();
    frames++;
    if (entering) {
      if (!fading && !InLevel() && was == 15 && Brightness() < 15) {
        g_ram[0x003e] = (uint8_t)s_level;
        g_ram[0x003f] = (uint8_t)(s_level >> 8);
        fading = true;
      }
      if (InLevel() && Brightness() == 15) { entering = false; out = 0; }
    } else {
      out = InLevel() ? 0 : out + 1;
    }
    /* Out of the level (lost, finished) or fed up with it: the next one,
     * from the map as it was, with all lives. */
    if (s_leave || out > kOutFrames || (entering && frames > 2400)) {
      if (!RtlLoadSnapshotFromMemory(map, map_size)) return 10;
      Dkc1ModsNewSession();
      g_ram[0x0579] |= 1; /* both Kongs */
      s_leave = false;
      entering = true;
      fading = false;
      frames = out = 0;
    }
  shown:
    /* Nobody looks at it: a picture is only drawn when one is to be sent. */
    if (Dkc1ScreensDue()) {
      Dkc1DrawPpuFrame();
      Dkc1ModsSendScreen();
    } else {
      Dkc1ScreensSkipped();
    }
    due += hz / 60.0;
    const double now = (double)SDL_GetPerformanceCounter();
    if (now > due + hz / 4) due = now; /* too slow for this computer: no catching up */
    else if (due > now) SDL_Delay((Uint32)((due - now) * 1000.0 / hz + 0.5));
  }
  Dkc1ModsShutdown();
  return 0;
}
