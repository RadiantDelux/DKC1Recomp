/* RetroAchievements integration (docs/RETROACHIEVEMENTS.md).
 *
 * rcheevos' rc_client does the game logic. This file supplies what the
 * client needs from the host:
 *   - memory reads in the RetroAchievements SNES address space;
 *   - HTTP requests on worker threads (libcurl, or WinHTTP on Windows),
 *     with every response delivered back on the main thread;
 *   - the stored session token, and notices through the mod overlay.
 *
 * The module never writes guest memory. Achievements run in softcore mode,
 * and evaluation pauses while a Lua mod is changing game memory. */

/* Windows headers first: engine headers redefine inline keywords that
 * winnt.h relies on, which otherwise duplicates NtCurrentTeb and friends. */
#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#undef FORCEINLINE /* types.h defines its own */
#endif

#include "dkc1_achievements.h"

#include "common_rtl.h"
#include "dkc1_mods.h"
#include "rc_client.h"
#include "rc_client_internal.h" /* trigger state, for DKC1_RA_DEBUG only */
#include "rhash/md5.h"

#include <SDL.h>
#include <stb_image.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <curl/curl.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifndef DKC1_BUILD_COMMIT
#define DKC1_BUILD_COMMIT "dev"
#endif

static rc_client_t *s_client;
static char s_hash[33];
static char s_token_path[1024];
static char s_user_agent[256];
static bool s_game_loaded;
static int s_login_state; /* Dkc1RaLogin */
static char s_last_error[160];
static bool s_reset_pending;
static bool s_mod_pause;
static uint32_t s_mod_writes_seen;
static int s_mod_quiet_frames;
static uint32_t s_mod_pause_notice_frame;
static uint32_t s_frames;

/* ------------------------------------------------------------------------ */
/* Messages                                                                  */

static void Say(const char *fmt, ...) {
  char text[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  fprintf(stderr, "[ra] %s\n", text);
#ifdef DKC1_HAVE_LUA
  Dkc1ModConsolePrint(text);
#endif
}

static void Notice(const char *fmt, ...) {
  char text[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  fprintf(stderr, "[ra] %s\n", text);
#ifdef DKC1_HAVE_LUA
  Dkc1ModConsolePrint(text);
  Dkc1ModsNotify(text);
#endif
}

static FILE *s_debug_log;
static void RC_CCONV LogMessage(const char *message, const rc_client_t *client) {
  (void)client;
  fprintf(stderr, "[ra] %s\n", message);
  if (s_debug_log) fprintf(s_debug_log, "%u log %s\n", s_frames, message);
}

/* ------------------------------------------------------------------------ */
/* Memory                                                                    */

/* RetroAchievements' SNES map: $000000-$01FFFF is WRAM ($7E0000-$7FFFFF)
 * and $020000 onwards is cartridge RAM. */
static uint32_t RC_CCONV ReadMemory(uint32_t address, uint8_t *buffer,
                                    uint32_t num_bytes, rc_client_t *client) {
  (void)client;
  for (uint32_t i = 0; i < num_bytes; i++) {
    const uint32_t a = address + i;
    if (a < 0x20000u) {
      buffer[i] = g_ram[a];
    } else if (g_sram && a - 0x20000u < (uint32_t)g_sram_size) {
      buffer[i] = g_sram[a - 0x20000u];
    } else {
      return i;
    }
  }
  return num_bytes;
}

/* ------------------------------------------------------------------------ */
/* HTTP                                                                      */

typedef struct Request {
  struct Request *next;
  char *url, *post, *content_type;
  char *body;
  size_t body_length, body_capacity;
  int status;
  rc_client_server_callback_t callback;
  void *callback_data;
  /* Badge fetches: NULL callback, decoded pixels or failure. */
  int badge;
  bool badge_ok;
  uint32_t badge_px[DKC1_RA_BADGE_SIZE * DKC1_RA_BADGE_SIZE];
  uint32_t full_px[DKC1_RA_BADGE_FULL * DKC1_RA_BADGE_FULL];
  int full_w, full_h;
} Request;

/* Badge cache: icons are fetched once, kept as PNG files in the user
 * directory and held here downscaled. */
enum { kMaxBadges = 320, kMaxBadgeFetches = 4 };
enum { kBadgeNone, kBadgeQueued, kBadgeFetching, kBadgeReady, kBadgeFailed };
typedef struct {
  char key[24];
  char url[256];
  int state;
  uint32_t px[DKC1_RA_BADGE_SIZE * DKC1_RA_BADGE_SIZE];
  /* Up to DKC1_RA_BADGE_FULL square at source resolution, for presenters
   * that draw overlay icons at window resolution. */
  uint32_t full[DKC1_RA_BADGE_FULL * DKC1_RA_BADGE_FULL];
  int full_w, full_h;
} Badge;
static Badge s_badges[kMaxBadges];
static int s_badge_count, s_badge_fetches;
static char s_badge_dir[1024];

/* DKC1_RA_DEBUG=1 (default off): save the game's achievement definitions and
 * log every trigger state change with its frame, under <user dir>/ra-debug.
 * The token is never written: only response bodies and states are. */
static char s_debug_dir[1024];

static SDL_mutex *s_done_lock;
static Request *s_done;

static char *Duplicate(const char *s) {
  if (!s) return NULL;
  const size_t n = strlen(s) + 1;
  char *d = malloc(n);
  if (d) memcpy(d, s, n);
  return d;
}

static bool Append(Request *r, const void *data, size_t n) {
  if (r->body_length + n + 1 > r->body_capacity) {
    size_t cap = r->body_capacity ? r->body_capacity * 2 : 4096;
    while (cap < r->body_length + n + 1) cap *= 2;
    char *grown = realloc(r->body, cap);
    if (!grown) return false;
    r->body = grown;
    r->body_capacity = cap;
  }
  memcpy(r->body + r->body_length, data, n);
  r->body_length += n;
  r->body[r->body_length] = 0;
  return true;
}

#ifdef _WIN32
static wchar_t *Widen(const char *s) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  wchar_t *w = n > 0 ? malloc((size_t)n * sizeof *w) : NULL;
  if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}

static void HttpPerform(Request *r) {
  r->status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
  wchar_t *url = Widen(r->url), *agent = Widen(s_user_agent);
  HINTERNET session = NULL, connection = NULL, request = NULL;
  wchar_t host[256], path[2048];
  URL_COMPONENTS parts = {0};
  parts.dwStructSize = sizeof parts;
  parts.lpszHostName = host;
  parts.dwHostNameLength = sizeof host / sizeof *host;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = sizeof path / sizeof *path;
  if (!url || !agent || !WinHttpCrackUrl(url, 0, 0, &parts)) goto done;
  session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) goto done;
  WinHttpSetTimeouts(session, 10000, 10000, 30000, 30000);
  connection = WinHttpConnect(session, host, parts.nPort, 0);
  if (!connection) goto done;
  request = WinHttpOpenRequest(
      connection, r->post ? L"POST" : L"GET", path, NULL,
      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
      parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
  if (!request) goto done;
  wchar_t headers[160] = L"";
  if (r->post) {
    _snwprintf(headers, sizeof headers / sizeof *headers - 1,
               L"Content-Type: %hs\r\n",
               r->content_type ? r->content_type
                               : "application/x-www-form-urlencoded");
  }
  const DWORD post_length = r->post ? (DWORD)strlen(r->post) : 0;
  if (!WinHttpSendRequest(request, headers[0] ? headers : WINHTTP_NO_ADDITIONAL_HEADERS,
                          headers[0] ? (DWORD)-1L : 0, r->post, post_length,
                          post_length, 0) ||
      !WinHttpReceiveResponse(request, NULL))
    goto done;
  DWORD code = 0, size = sizeof code;
  if (!WinHttpQueryHeaders(request,
                           WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &code, &size,
                           WINHTTP_NO_HEADER_INDEX))
    goto done;
  for (;;) {
    DWORD available = 0, read = 0;
    char chunk[8192];
    if (!WinHttpQueryDataAvailable(request, &available)) goto done;
    if (!available) break;
    if (available > sizeof chunk) available = sizeof chunk;
    if (!WinHttpReadData(request, chunk, available, &read)) goto done;
    if (!read) break;
    if (!Append(r, chunk, read)) goto done;
  }
  r->status = (int)code;
done:
  if (request) WinHttpCloseHandle(request);
  if (connection) WinHttpCloseHandle(connection);
  if (session) WinHttpCloseHandle(session);
  free(url);
  free(agent);
}
#else
static size_t CurlWrite(char *data, size_t size, size_t count, void *user) {
  return Append(user, data, size * count) ? size * count : 0;
}

static void HttpPerform(Request *r) {
  r->status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
  CURL *curl = curl_easy_init();
  if (!curl) return;
  struct curl_slist *headers = NULL;
  char content_type[160];
  curl_easy_setopt(curl, CURLOPT_URL, r->url);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, s_user_agent);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWrite);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, r);
  if (r->post) {
    snprintf(content_type, sizeof content_type, "Content-Type: %s",
             r->content_type ? r->content_type
                             : "application/x-www-form-urlencoded");
    headers = curl_slist_append(headers, content_type);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, r->post);
  }
  if (curl_easy_perform(curl) == CURLE_OK) {
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    r->status = (int)code;
  }
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
}
#endif

/* Box filter of an RGBA image to size x size, keeping straight alpha. */
static void BoxFilter(const unsigned char *img, int w, int h, int size,
                      uint32_t *out) {
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      const int x0 = x * w / size, x1 = (x + 1) * w / size > x0 ? (x + 1) * w / size : x0 + 1;
      const int y0 = y * h / size, y1 = (y + 1) * h / size > y0 ? (y + 1) * h / size : y0 + 1;
      uint32_t sr = 0, sg = 0, sb = 0, sa = 0, count = 0;
      for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) {
          const unsigned char *p = img + ((size_t)yy * w + xx) * 4;
          sr += p[0] * p[3];
          sg += p[1] * p[3];
          sb += p[2] * p[3];
          sa += p[3];
          count++;
        }
      uint32_t px = 0;
      if (sa) {
        px = ((sa / count) << 24) | ((sr / sa) << 16) | ((sg / sa) << 8) | (sb / sa);
      }
      out[y * size + x] = px;
    }
}

static void DecodeBadge(Request *r) {
  int w = 0, h = 0, n = 0;
  unsigned char *img = stbi_load_from_memory(
      (const unsigned char *)r->body, (int)r->body_length, &w, &h, &n, 4);
  if (!img || w <= 0 || h <= 0) {
    stbi_image_free(img);
    return;
  }
  BoxFilter(img, w, h, DKC1_RA_BADGE_SIZE, r->badge_px);
  if (w <= DKC1_RA_BADGE_FULL && h <= DKC1_RA_BADGE_FULL) {
    for (int i = 0; i < w * h; i++) {
      const unsigned char *p = img + (size_t)i * 4;
      r->full_px[i] = ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) |
                      ((uint32_t)p[1] << 8) | p[2];
    }
    r->full_w = w;
    r->full_h = h;
  } else {
    BoxFilter(img, w, h, DKC1_RA_BADGE_FULL, r->full_px);
    r->full_w = r->full_h = DKC1_RA_BADGE_FULL;
  }
  stbi_image_free(img);
  r->badge_ok = true;
}

static bool ReadCachedFile(const char *path, Request *r) {
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  char chunk[8192];
  size_t n;
  bool ok = true;
  while (ok && (n = fread(chunk, 1, sizeof chunk, f)) > 0) ok = Append(r, chunk, n);
  fclose(f);
  return ok && r->body_length > 0;
}

static void BadgePath(char *path, size_t size, const char *key) {
  snprintf(path, size, "%s/%s.png", s_badge_dir, key);
}

static int SDLCALL RequestThread(void *data) {
  Request *r = data;
  if (r->callback) {
    HttpPerform(r);
  } else {
    char path[1200];
    BadgePath(path, sizeof path, s_badges[r->badge].key);
    if (!ReadCachedFile(path, r)) {
      r->body_length = 0;
      HttpPerform(r);
      if (r->status == 200 && r->body_length) {
        char temp[1220];
        snprintf(temp, sizeof temp, "%s.part", path);
        FILE *f = fopen(temp, "wb");
        if (f) {
          const bool ok = fwrite(r->body, 1, r->body_length, f) == r->body_length;
          fclose(f);
          remove(path);
          if (!ok || rename(temp, path) != 0) remove(temp);
        }
      }
    }
    if (r->body_length) DecodeBadge(r);
  }
  SDL_LockMutex(s_done_lock);
  r->next = s_done;
  s_done = r;
  SDL_UnlockMutex(s_done_lock);
  return 0;
}

static void FreeRequest(Request *r) {
  free(r->url);
  free(r->post);
  free(r->content_type);
  free(r->body);
  free(r);
}

static void RC_CCONV ServerCall(const rc_api_request_t *request,
                                rc_client_server_callback_t callback,
                                void *callback_data, rc_client_t *client) {
  (void)client;
  Request *r = calloc(1, sizeof *r);
  if (r) {
    r->url = Duplicate(request->url);
    r->post = Duplicate(request->post_data);
    r->content_type = Duplicate(request->content_type);
    r->callback = callback;
    r->callback_data = callback_data;
  }
  SDL_Thread *thread = r && r->url
      ? SDL_CreateThread(RequestThread, "ra-http", r) : NULL;
  if (!thread) {
    rc_api_server_response_t response = {0};
    response.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
    if (r) FreeRequest(r);
    callback(&response, callback_data);
    return;
  }
  SDL_DetachThread(thread);
}

/* Responses reach rc_client on the main thread, in arrival order. */
static void DeliverResponses(void) {
  SDL_LockMutex(s_done_lock);
  Request *list = s_done;
  s_done = NULL;
  SDL_UnlockMutex(s_done_lock);
  Request *ordered = NULL;
  while (list) {
    Request *next = list->next;
    list->next = ordered;
    ordered = list;
    list = next;
  }
  while (ordered) {
    Request *r = ordered;
    ordered = r->next;
    if (!r->callback) {
      Badge *b = &s_badges[r->badge];
      if (r->badge_ok) {
        memcpy(b->px, r->badge_px, sizeof b->px);
        memcpy(b->full, r->full_px, sizeof b->full);
        b->full_w = r->full_w;
        b->full_h = r->full_h;
      }
      b->state = r->badge_ok ? kBadgeReady : kBadgeFailed;
      s_badge_fetches--;
      FreeRequest(r);
      continue;
    }
    if (s_debug_dir[0] && r->post && strstr(r->post, "r=achievementsets") &&
        r->body) {
      char path[1100];
      snprintf(path, sizeof path, "%s/achievementsets.json", s_debug_dir);
      FILE *f = fopen(path, "wb");
      if (f) {
        fwrite(r->body, 1, r->body_length, f);
        fclose(f);
        fprintf(stderr, "[ra] debug: definitions saved to %s\n", path);
      }
    }
    rc_api_server_response_t response;
    response.body = r->body ? r->body : "";
    response.body_length = r->body_length;
    response.http_status_code = r->status;
    r->callback(&response, r->callback_data);
    FreeRequest(r);
  }
}

static Badge *FindBadge(const char *key) {
  for (int i = 0; i < s_badge_count; i++)
    if (strcmp(s_badges[i].key, key) == 0) return &s_badges[i];
  return NULL;
}

static void QueueBadge(const char *key, const char *url) {
  if (!key || !*key || !url || !*url || FindBadge(key) ||
      s_badge_count >= kMaxBadges)
    return;
  Badge *b = &s_badges[s_badge_count++];
  snprintf(b->key, sizeof b->key, "%s", key);
  snprintf(b->url, sizeof b->url, "%s", url);
  b->state = kBadgeQueued;
}

/* A few fetches at a time, oldest first. */
static void StartBadgeFetches(void) {
  for (int i = 0; i < s_badge_count && s_badge_fetches < kMaxBadgeFetches; i++) {
    Badge *b = &s_badges[i];
    if (b->state != kBadgeQueued) continue;
    Request *r = calloc(1, sizeof *r);
    if (!r || !(r->url = Duplicate(b->url))) {
      if (r) FreeRequest(r);
      b->state = kBadgeFailed;
      continue;
    }
    r->badge = i;
    SDL_Thread *thread = SDL_CreateThread(RequestThread, "ra-badge", r);
    if (!thread) {
      FreeRequest(r);
      b->state = kBadgeFailed;
      continue;
    }
    SDL_DetachThread(thread);
    b->state = kBadgeFetching;
    s_badge_fetches++;
  }
}

static void BadgeKey(char *key, size_t size, const rc_client_achievement_t *a,
                     bool unlocked) {
  snprintf(key, size, "%s%s", a->badge_name, unlocked ? "" : "_lock");
}

static void QueueAchievementBadge(const rc_client_achievement_t *a, bool unlocked) {
  char key[24], url[256];
  BadgeKey(key, sizeof key, a, unlocked);
  /* The server sends both URLs; older data falls back to the media host. */
  const char *known = unlocked ? a->badge_url : a->badge_locked_url;
  url[0] = 0;
  if (known && *known) {
    snprintf(url, sizeof url, "%s", known);
  } else if (rc_client_achievement_get_image_url(
                 a, unlocked ? RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED
                             : RC_CLIENT_ACHIEVEMENT_STATE_ACTIVE,
                 url, sizeof url) != RC_OK || !url[0]) {
    if (!a->badge_name[0]) return;
    snprintf(url, sizeof url, "https://media.retroachievements.org/Badge/%s.png", key);
  }
  QueueBadge(key, url);
}

const uint32_t *Dkc1AchievementsBadge(const char *key) {
  const Badge *b = key ? FindBadge(key) : NULL;
  return b && b->state == kBadgeReady ? b->px : NULL;
}

const uint32_t *Dkc1AchievementsBadgeFull(const char *key, int *w, int *h) {
  const Badge *b = key ? FindBadge(key) : NULL;
  if (!b || b->state != kBadgeReady || !b->full_w) return NULL;
  *w = b->full_w;
  *h = b->full_h;
  return b->full;
}

/* ------------------------------------------------------------------------ */
/* Stored session                                                            */

static bool ReadToken(char *user, size_t user_size, char *token,
                      size_t token_size) {
  FILE *f = fopen(s_token_path, "r");
  if (!f) return false;
  char line[512];
  user[0] = token[0] = 0;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (strncmp(line, "user=", 5) == 0) snprintf(user, user_size, "%s", line + 5);
    if (strncmp(line, "token=", 6) == 0) snprintf(token, token_size, "%s", line + 6);
  }
  fclose(f);
  return user[0] && token[0];
}

static void WriteToken(const char *user, const char *token) {
#ifdef _WIN32
  FILE *f = fopen(s_token_path, "w");
#else
  const int fd = open(s_token_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
#endif
  if (!f) {
    Say("Could not save the RetroAchievements session in %s", s_token_path);
    return;
  }
  fprintf(f, "# RetroAchievements session token (not the password).\n"
             "user=%s\ntoken=%s\n", user, token);
  fclose(f);
}

/* ------------------------------------------------------------------------ */
/* Login and game                                                            */

static void Summary(void) {
  const rc_client_game_t *game = rc_client_get_game_info(s_client);
  if (!game) return;
  if (!rc_client_has_achievements(s_client)) {
    Notice("%s has no achievements yet", game->title);
    return;
  }
  rc_client_user_game_summary_t summary;
  rc_client_get_user_game_summary(s_client, &summary);
  Notice("%s: %u of %u achievements (softcore)", game->title,
         summary.num_unlocked_achievements, summary.num_core_achievements);
}

/* Unlocked icons for every achievement (unlock popups), locked icons for
 * the ones still to earn (the list). */
static void PrefetchBadges(void) {
  rc_client_achievement_list_t *list = rc_client_create_achievement_list(
      s_client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
      RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
  if (!list) return;
  for (uint32_t b = 0; b < list->num_buckets; b++)
    for (uint32_t i = 0; i < list->buckets[b].num_achievements; i++) {
      const rc_client_achievement_t *a = list->buckets[b].achievements[i];
      QueueAchievementBadge(a, true);
      if (!a->unlocked) QueueAchievementBadge(a, false);
    }
  rc_client_destroy_achievement_list(list);
}

static void RC_CCONV GameLoaded(int result, const char *error,
                                rc_client_t *client, void *userdata) {
  (void)client;
  (void)userdata;
  if (result == RC_OK) {
    s_game_loaded = true;
    s_last_error[0] = 0;
    PrefetchBadges();
    Summary();
    if (s_mod_pause) Notice("Achievements wait while a mod changes game memory");
  } else if (result == RC_NO_GAME_LOADED || result == RC_NOT_FOUND) {
    snprintf(s_last_error, sizeof s_last_error,
             "RetroAchievements does not recognise this ROM");
    Notice("RetroAchievements does not recognise this ROM (%s)", s_hash);
  } else {
    snprintf(s_last_error, sizeof s_last_error, "Could not load the game: %s",
             error ? error : rc_error_str(result));
    Notice("RetroAchievements: could not load the game: %s",
           error ? error : rc_error_str(result));
  }
}

static void LoadGame(void) {
  s_game_loaded = false;
  rc_client_begin_load_game(s_client, s_hash, GameLoaded, NULL);
}

static void RC_CCONV LoggedIn(int result, const char *error,
                              rc_client_t *client, void *userdata) {
  (void)userdata;
  if (result != RC_OK) {
    s_login_state = kDkc1RaLoggedOut;
    snprintf(s_last_error, sizeof s_last_error, "Login failed: %s",
             error ? error : rc_error_str(result));
    Notice("RetroAchievements login failed: %s",
           error ? error : rc_error_str(result));
    if (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN)
      remove(s_token_path);
    return;
  }
  const rc_client_user_t *user = rc_client_get_user_info(client);
  s_login_state = kDkc1RaLoggedIn;
  s_last_error[0] = 0;
  if (user && user->token) WriteToken(user->username, user->token);
  Notice("RetroAchievements: logged in as %s",
         user && user->display_name ? user->display_name : "?");
  LoadGame();
}

void Dkc1AchievementsLogin(const char *user, const char *password) {
  if (!s_client) {
    Say("RetroAchievements is off (DKC1_RETROACHIEVEMENTS=0)");
    return;
  }
  if (!user || !*user || !password || !*password) {
    Say("Usage: /ra login NAME, then type the password");
    return;
  }
  if (rc_client_get_user_info(s_client)) {
    rc_client_unload_game(s_client);
    rc_client_logout(s_client);
  }
  Say("Logging in to RetroAchievements as %s...", user);
  s_login_state = kDkc1RaLoggingIn;
  s_last_error[0] = 0;
  rc_client_begin_login_with_password(s_client, user, password, LoggedIn, NULL);
}

/* ------------------------------------------------------------------------ */
/* Events                                                                    */

enum { kMaxPopups = 8 };
static Dkc1RaPopup s_popups[kMaxPopups];
static int s_popup_head, s_popup_count;

static void PushPopup(const rc_client_achievement_t *a) {
  QueueAchievementBadge(a, true);
  if (s_popup_count == kMaxPopups) {
    s_popup_head = (s_popup_head + 1) % kMaxPopups;
    s_popup_count--;
  }
  Dkc1RaPopup *p = &s_popups[(s_popup_head + s_popup_count++) % kMaxPopups];
  memset(p, 0, sizeof *p);
  snprintf(p->title, sizeof p->title, "%s", a->title);
  snprintf(p->description, sizeof p->description, "%s", a->description);
  BadgeKey(p->badge, sizeof p->badge, a, true);
  p->points = a->points;
}

bool Dkc1AchievementsTakePopup(Dkc1RaPopup *popup) {
  if (!s_popup_count) return false;
  *popup = s_popups[s_popup_head];
  s_popup_head = (s_popup_head + 1) % kMaxPopups;
  s_popup_count--;
  return true;
}

static void RC_CCONV Event(const rc_client_event_t *event, rc_client_t *client) {
  (void)client;
  switch (event->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
      PushPopup(event->achievement);
      Say("Achievement unlocked: %s (%u)", event->achievement->title,
          event->achievement->points);
      Say("  %s", event->achievement->description);
      break;
    case RC_CLIENT_EVENT_GAME_COMPLETED:
      Notice("Every achievement is unlocked. Well done!");
      break;
    case RC_CLIENT_EVENT_LEADERBOARD_STARTED:
      Notice("Leaderboard attempt: %s", event->leaderboard->title);
      break;
    case RC_CLIENT_EVENT_LEADERBOARD_FAILED:
      Notice("Leaderboard attempt failed: %s", event->leaderboard->title);
      break;
    case RC_CLIENT_EVENT_LEADERBOARD_SUBMITTED:
      Notice("Leaderboard %s: %s submitted", event->leaderboard->title,
             event->leaderboard->tracker_value
                 ? event->leaderboard->tracker_value : "");
      break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
      Notice("RetroAchievements server error: %s",
             event->server_error->error_message
                 ? event->server_error->error_message : "unknown");
      break;
    case RC_CLIENT_EVENT_DISCONNECTED:
      Notice("RetroAchievements offline: unlocks will be sent later");
      break;
    case RC_CLIENT_EVENT_RECONNECTED:
      Notice("RetroAchievements back online");
      break;
    default:
      break;
  }
}

/* ------------------------------------------------------------------------ */
/* Lifecycle                                                                 */

void Dkc1AchievementsHashRom(const uint8_t *rom, size_t rom_size) {
  s_hash[0] = 0;
  if (!rom || !rom_size) return;
  /* RetroAchievements hashes SNES ROMs with MD5, skipping a copier header. */
  const size_t skip = (rom_size % 0x2000u) == 512u ? 512u : 0u;
  md5_state_t md5;
  md5_byte_t digest[16];
  md5_init(&md5);
  for (size_t o = skip; o < rom_size; o += 0x10000u) {
    const size_t n = rom_size - o < 0x10000u ? rom_size - o : 0x10000u;
    md5_append(&md5, rom + o, (int)n);
  }
  md5_finish(&md5, digest);
  for (int i = 0; i < 16; i++) snprintf(s_hash + i * 2, 3, "%02x", digest[i]);
}

void Dkc1AchievementsInit(const char *user_dir) {
  const char *enabled = getenv("DKC1_RETROACHIEVEMENTS");
  if (s_client || !s_hash[0] || (enabled && strcmp(enabled, "0") == 0))
    return;

  snprintf(s_token_path, sizeof s_token_path, "%s/retroachievements.cfg",
           user_dir && *user_dir ? user_dir : ".");
  snprintf(s_badge_dir, sizeof s_badge_dir, "%s/ra-badges",
           user_dir && *user_dir ? user_dir : ".");
#ifdef _WIN32
  _mkdir(s_badge_dir);
#else
  mkdir(s_badge_dir, 0755);
#endif

#ifndef _WIN32
  curl_global_init(CURL_GLOBAL_DEFAULT);
#endif
  s_done_lock = SDL_CreateMutex();
  s_client = rc_client_create(ReadMemory, ServerCall);
  if (!s_done_lock || !s_client) {
    fprintf(stderr, "[ra] could not start RetroAchievements\n");
    if (s_client) rc_client_destroy(s_client);
    s_client = NULL;
    return;
  }
#if defined(_WIN32)
  const char *os = "Windows";
#elif defined(__APPLE__)
  const char *os = "macOS";
#else
  const char *os = "Linux";
#endif
  int n = snprintf(s_user_agent, sizeof s_user_agent, "DKC1Recomp/%s (%s) ",
                   DKC1_BUILD_COMMIT, os);
  if (n > 0 && (size_t)n < sizeof s_user_agent)
    rc_client_get_user_agent_clause(s_client, s_user_agent + n,
                                    sizeof s_user_agent - (size_t)n);
  const char *debug = getenv("DKC1_RA_DEBUG");
  if (debug && *debug && strcmp(debug, "0") != 0) {
    snprintf(s_debug_dir, sizeof s_debug_dir, "%s/ra-debug",
             user_dir && *user_dir ? user_dir : ".");
#ifdef _WIN32
    _mkdir(s_debug_dir);
#else
    mkdir(s_debug_dir, 0755);
#endif
    char path[1100];
    snprintf(path, sizeof path, "%s/trace.log", s_debug_dir);
    s_debug_log = fopen(path, "w");
  }
  rc_client_enable_logging(s_client,
                           s_debug_log ? RC_CLIENT_LOG_LEVEL_INFO
                                       : RC_CLIENT_LOG_LEVEL_WARN,
                           LogMessage);
  rc_client_set_hardcore_enabled(s_client, 0);
  rc_client_set_event_handler(s_client, Event);
  /* Test hook: point the client at a local mock server. */
  const char *host = getenv("DKC1_RA_HOST");
  if (host && *host) {
    rc_client_set_host(s_client, host);
    fprintf(stderr, "[ra] using test server %s\n", host);
  }

  char user[128], token[256];
  if (ReadToken(user, sizeof user, token, sizeof token)) {
    s_login_state = kDkc1RaLoggingIn;
    rc_client_begin_login_with_token(s_client, user, token, LoggedIn, NULL);
  } else {
    fprintf(stderr, "[ra] not logged in; open the console and type /ra login NAME\n");
  }
}

void Dkc1AchievementsShutdown(void) {
  if (!s_client) return;
  if (s_debug_log) fclose(s_debug_log);
  s_debug_log = NULL;
  /* Worker threads still in flight finish into the done list, which is
   * never delivered again: rc_client is gone. */
  rc_client_destroy(s_client);
  s_client = NULL;
}

/* Mods may write WRAM (infinite lives, warps, spawns). While they do,
 * achievements wait; one quiet second later every trigger is re-armed so a
 * changed value cannot count as progress. */
static bool ModsChangingMemory(void) {
#ifdef DKC1_HAVE_LUA
  const uint32_t writes = Dkc1ModsGameWriteCount();
  if (writes != s_mod_writes_seen) {
    s_mod_writes_seen = writes;
    s_mod_quiet_frames = 0;
    if (!s_mod_pause && s_game_loaded &&
        (s_mod_pause_notice_frame == 0 ||
         s_frames - s_mod_pause_notice_frame > 60u * 60u)) {
      s_mod_pause_notice_frame = s_frames ? s_frames : 1;
      Notice("Achievements wait while a mod changes game memory");
    }
    s_mod_pause = true;
  }
  if (s_mod_pause && ++s_mod_quiet_frames >= 60) {
    s_mod_pause = false;
    s_reset_pending = true;
  }
#endif
  return s_mod_pause;
}

/* DKC1_RA_DEBUG: one line per trigger state change. */
static void TraceStates(const char *why) {
  enum { kMaxTraced = 512 };
  static uint32_t ids[kMaxTraced];
  static uint8_t states[kMaxTraced];
  static int count;
  static const char *const names[] = {"inactive", "waiting", "active",
                                      "paused",   "reset",   "triggered",
                                      "primed",   "disabled"};
  if (!s_debug_log || !s_game_loaded) return;
  rc_client_achievement_list_t *list = rc_client_create_achievement_list(
      s_client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE_AND_UNOFFICIAL,
      RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
  if (!list) return;
  for (uint32_t b = 0; b < list->num_buckets; b++)
    for (uint32_t i = 0; i < list->buckets[b].num_achievements; i++) {
      const rc_client_achievement_t *a = list->buckets[b].achievements[i];
      const rc_client_achievement_info_t *info =
          (const rc_client_achievement_info_t *)a;
      const int st = info->trigger ? info->trigger->state : 0;
      int k = 0;
      while (k < count && ids[k] != a->id) k++;
      if (k == count) {
        if (count == kMaxTraced) continue;
        ids[count] = a->id;
        states[count++] = 0xff;
      }
      if (states[k] == st) continue;
      states[k] = (uint8_t)st;
      fprintf(s_debug_log, "%u %s %u %s \"%s\"\n", s_frames, why, a->id,
              st >= 0 && st < 8 ? names[st] : "?", a->title);
    }
  rc_client_destroy_achievement_list(list);
  fflush(s_debug_log);
}

void Dkc1AchievementsFrame(void) {
  if (!s_client) return;
  s_frames++;
  DeliverResponses();
  StartBadgeFetches();
  if (ModsChangingMemory()) {
    rc_client_idle(s_client);
    if (s_debug_log && s_mod_quiet_frames == 0)
      fprintf(s_debug_log, "%u mods-writing\n", s_frames);
    return;
  }
  if (s_reset_pending) {
    s_reset_pending = false;
    rc_client_reset(s_client);
  }
  rc_client_do_frame(s_client);
  TraceStates("frame");
}

void Dkc1AchievementsIdle(void) {
  if (!s_client) return;
  DeliverResponses();
  StartBadgeFetches();
  rc_client_idle(s_client);
}

void Dkc1AchievementsStateLoaded(void) {
  if (s_client) s_reset_pending = true;
}

/* ------------------------------------------------------------------------ */
/* Console                                                                   */

static void ListAchievements(void) {
  rc_client_achievement_list_t *list = rc_client_create_achievement_list(
      s_client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
      RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
  if (!list || !list->num_buckets) {
    Say("No achievements loaded");
    if (list) rc_client_destroy_achievement_list(list);
    return;
  }
  for (uint32_t b = 0; b < list->num_buckets; b++) {
    const rc_client_achievement_bucket_t *bucket = &list->buckets[b];
    Say("%s:", bucket->label);
    for (uint32_t i = 0; i < bucket->num_achievements; i++) {
      const rc_client_achievement_t *a = bucket->achievements[i];
      Say(" %c %s (%u)%s%s", a->unlocked ? '*' : '-', a->title, a->points,
          a->measured_progress[0] ? " " : "", a->measured_progress);
    }
  }
  rc_client_destroy_achievement_list(list);
}

void Dkc1AchievementsCommand(const char *args) {
  while (args && *args == ' ') args++;
  if (!args) args = "";
  if (!s_client) {
    Say("RetroAchievements is off (DKC1_RETROACHIEVEMENTS=0)");
    return;
  }
  if (strcmp(args, "logout") == 0) {
    if (!rc_client_get_user_info(s_client)) {
      remove(s_token_path);
      Say("Not logged in");
      return;
    }
    Dkc1AchievementsLogout();
    return;
  }
  if (strcmp(args, "list") == 0) {
    ListAchievements();
    return;
  }
  if (*args && strcmp(args, "status") != 0) {
    Say("/ra [status]  /ra login NAME  /ra list  /ra logout");
    return;
  }
  const rc_client_user_t *user = rc_client_get_user_info(s_client);
  Say("ROM hash %s, softcore", s_hash);
  if (!user) {
    Say("Not logged in. Type /ra login NAME");
    return;
  }
  Say("Logged in as %s", user->display_name);
  if (s_game_loaded) Summary();
  if (s_mod_pause) Say("Waiting: a mod is changing game memory");
}

/* ------------------------------------------------------------------------ */
/* Menu data                                                                 */

void Dkc1AchievementsLogout(void) {
  if (!s_client) return;
  if (rc_client_get_user_info(s_client)) {
    rc_client_unload_game(s_client);
    rc_client_logout(s_client);
  }
  s_game_loaded = false;
  s_login_state = kDkc1RaLoggedOut;
  s_last_error[0] = 0;
  remove(s_token_path);
  Say("Logged out of RetroAchievements; the saved session was removed");
}

void Dkc1AchievementsGetStatus(Dkc1RaStatus *status) {
  memset(status, 0, sizeof *status);
  if (!s_client) {
    status->login = kDkc1RaDisabled;
    return;
  }
  status->login = s_login_state;
  snprintf(status->error, sizeof status->error, "%s", s_last_error);
  status->waiting_for_mods = s_mod_pause;
  const rc_client_user_t *user = rc_client_get_user_info(s_client);
  if (user) {
    status->login = kDkc1RaLoggedIn;
    snprintf(status->user, sizeof status->user, "%s", user->display_name);
    status->score = user->score_softcore;
  }
  const rc_client_game_t *game = s_game_loaded ? rc_client_get_game_info(s_client) : NULL;
  if (game) {
    status->game_loaded = true;
    snprintf(status->game, sizeof status->game, "%s", game->title);
    rc_client_user_game_summary_t summary;
    rc_client_get_user_game_summary(s_client, &summary);
    status->unlocked = summary.num_unlocked_achievements;
    status->total = summary.num_core_achievements;
    status->points_unlocked = summary.points_unlocked;
    status->points_total = summary.points_core;
  }
}

int Dkc1AchievementsList(Dkc1RaRow *rows, int max_rows) {
  if (!s_client || !s_game_loaded || max_rows <= 0) return 0;
  rc_client_achievement_list_t *list = rc_client_create_achievement_list(
      s_client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
      RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
  if (!list) return 0;
  int n = 0;
  for (uint32_t b = 0; b < list->num_buckets && n < max_rows; b++) {
    const rc_client_achievement_bucket_t *bucket = &list->buckets[b];
    Dkc1RaRow *header = &rows[n++];
    memset(header, 0, sizeof *header);
    header->header = true;
    snprintf(header->title, sizeof header->title, "%s (%u)", bucket->label,
             bucket->num_achievements);
    for (uint32_t i = 0; i < bucket->num_achievements && n < max_rows; i++) {
      const rc_client_achievement_t *a = bucket->achievements[i];
      Dkc1RaRow *row = &rows[n++];
      memset(row, 0, sizeof *row);
      snprintf(row->title, sizeof row->title, "%s", a->title);
      snprintf(row->description, sizeof row->description, "%s", a->description);
      snprintf(row->progress, sizeof row->progress, "%s", a->measured_progress);
      row->points = a->points;
      row->unlocked = a->unlocked != 0;
      BadgeKey(row->badge, sizeof row->badge, a, row->unlocked);
      QueueAchievementBadge(a, row->unlocked);
    }
  }
  rc_client_destroy_achievement_list(list);
  return n;
}

bool Dkc1AchievementsHasPopup(void) { return s_popup_count > 0; }
