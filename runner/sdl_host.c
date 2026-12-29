/* Shared macOS/Windows SDL2 frontend for DKC1Recomp.
 *
 * The recompiled cartridge/runtime stays identical to the Win32 and headless
 * hosts. This file owns only host presentation, input, queued audio, timing,
 * and user-facing save/repro shortcuts.
 */
#include "dkc1_blank_scan.h"
#include "dkc1_baby_kong.h"
#include "dkc1_dixie_mod.h"
#include "snes/dma.h"
#include "dkc1_debug_dump.h"
#include "dkc1_flight_recorder.h"
#include "dkc1_game.h"
#include "dkc1_invariant_monitor.h"
#include "dkc1_haptics.h"
#include "dkc1_msu1.h"
#include "dkc1_script.h"
#include "dkc1_video.h"
#include "dkc1_mods.h"
#include "dkc1_touch.h"
#include "dkc1_bots.h"
/* The phones (iOS, Android; Android also defines __linux__) share the
 * fullscreen, touch-first paths. */
#if defined(DKC1_IOS) || defined(__ANDROID__)
#define DKC1_MOBILE 1
#endif
/* The OpenGL presenter (windows_graphics.c): OpenGL 3.3 on Windows and
 * Linux, OpenGL ES 3.0 on the phones. */
#if defined(_WIN32) || defined(__linux__) || defined(DKC1_IOS)
#define DKC1_GL_PRESENTER 1
#endif
#ifdef __ANDROID__
#include "android/android_bridge.h"
#endif
#ifdef DKC1_IOS
#include "ios/ios_safe_area.h"
#include "windows_platform.h" /* shared OpenGL (ES) presenter entry points */
#endif
#include "dkc1_title_scene.h"
#include <time.h>
#include "dkc1_achievements.h"
#include "input_playback.h"
#include "desktop_audio_rate.h"
#include "desktop_rewind.h"
#include "desktop_sram.h"
#include "desktop_input.h"
#include "macos_controls.h"
#include "macos_pause_menu.h"
#include "desktop_filter.h"
#include "macos_file_picker.h"
#include "macos_metal_presenter.h"
#include "verified_rom.h"
#include "wram_dump.h"

#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "audio_trace.h"
#include "snes/snes.h"
#include "snes/apu.h"
#include "snes/dsp.h"

#include <SDL.h>
#ifdef _WIN32
#undef HIBYTE
#endif
#include <SDL_syswm.h>

#include <float.h>
#include <math.h>
#include <limits.h>
#ifdef _WIN32
#include "windows_compat.h"
#include "windows_platform.h"
#elif defined(__linux__)
#include "linux_compat.h"
#include "windows_platform.h" /* shared OpenGL presenter entry points */
#include <pthread.h>
#include <unistd.h>
#else
#include <mach/mach_time.h>
#include <pthread.h>
#include <unistd.h>
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef DKC1_BUILD_COMMIT
#define DKC1_BUILD_COMMIT "untracked"
#endif
#ifndef DKC1_BUILD_CONFIG
#define DKC1_BUILD_CONFIG "macos-dev"
#endif

enum {
  kSnesPixelAspectNumerator = 7,
  kSnesPixelAspectDenominator = 6,
  kAudioRate = 32040, /* S-DSP native rate */
  kAudioChannels = 2,
  /* One host frame of output at up to 192 kHz plus the servo's margin. */
  kAudioScratchFrames = 4096,
  kAudioFramesPerBlock = 536, /* natives per emulated frame, rounded up */
  kAudioRingStartFrames = 2136,
};

static const double kHostPresentationFramesPerSecond = 60.0;
static Dkc1SramStore s_sram_store;
static int s_sram_error_reported;
static const double kMacNativeDisplayFramesPerSecond = 120.0;
static const double kHostWorkGuardSeconds = 0.006;
static const double kMacSubmitLeadSeconds = 0.004;
/* Busy-wait tail before a presentation deadline. The OS sleep covers the rest
 * of the wait; the spin only absorbs its wake-up lateness, which is measured
 * at under 0.65 ms (p99.9) for absolute clock_nanosleep on Linux. Windows'
 * high-resolution waitable timer is coarser, and the macOS value is the one
 * the display-link pacing was tuned with. Every spun millisecond is a
 * millisecond of a core burnt per wait. */
#if defined(__APPLE__)
static const double kMacFinalSpinSeconds = 0.0015;
#elif defined(_WIN32)
static const double kMacFinalSpinSeconds = 0.0010;
#else
static const double kMacFinalSpinSeconds = 0.00075;
#endif

enum {
  kHapticRequestNone = 0,
  kHapticRequestPulse,
  kHapticRequestStop,
};

typedef struct Dkc1HapticWorker {
  SDL_mutex *mutex;
  SDL_cond *condition;
  SDL_Thread *thread;
  int request;
  int busy;
  int shutdown;
} Dkc1HapticWorker;

typedef struct Dkc1FramePacer {
  double frequency;
  double ticks_per_frame;
  double next_deadline;
  double estimated_work_ticks;
  double previous_present;
  double title_window_start;
  double interval_sum;
  double interval_min;
  double interval_max;
  double work_sum;
  double work_max;
  double present_wait_sum;
  double present_wait_max;
  double last_work_ticks;
  double last_present_wait_ticks;
  double last_wake_lateness_ticks;
  double last_work_reserve_ticks;
  uint64_t presented_frames;
  uint64_t interval_count;
  uint64_t present_wait_count;
  uint64_t title_window_intervals;
  uint64_t long_intervals;
  uint64_t reanchors;
} Dkc1FramePacer;

typedef struct Dkc1DisplayPacer {
  double previous_timestamp;
  double callback_interval;
  double interval_sum;
  double interval_min;
  double interval_max;
  unsigned long long previous_callback_number;
  uint64_t interval_count;
  uint64_t skipped_callbacks;
  uint64_t wait_timeouts;
} Dkc1DisplayPacer;

typedef struct Dkc1FrameWorkProfile {
  double events;
  double input;
  double emulation;
  double ppu;
  double diagnostics;
  double audio;
  double title;
} Dkc1FrameWorkProfile;

typedef struct Dkc1PacingLog {
  FILE *stream;
  double last_submit;
  double last_present;
  double target;
  double wait_ms;
  double setup_ms;
  double emulation_ms;
  double render_ms;
  double diagnostics_ms;
  double audio_ms;
  long test_stall_frame;
  unsigned test_stall_ms;
  int header_written;
  int test_stall_fired;
} Dkc1PacingLog;

static uint8_t s_pixels[kDkc1VideoMaxWidth * kDkc1VideoHeight * 4];
static SDL_Window *s_window;
static SDL_Renderer *s_renderer;
static SDL_Texture *s_texture;
static SDL_AudioDeviceID s_audio_device;
static SDL_GameController *s_controllers[2];
#define s_controller s_controllers[0]
static Dkc1Controls s_controls;
static uint32_t s_host_actions, s_previous_host_actions;
static int s_fast_forward, s_rewinding;
static Dkc1RewindHistory s_rewind;
static uint8_t *s_rewind_scratch;
static size_t s_rewind_state_capacity;
/* Device rate the engine resamples to. The S-DSP's 32040 Hz output is
 * converted exactly once, by the engine's band-limited resampler, straight to
 * the rate the hardware runs at; asking SDL for 32040 would add SDL's own
 * conversion after it. */
static int s_audio_device_rate = kAudioRate;
static double s_audio_fill_average = -1.0;
static double s_audio_target_frames, s_audio_ratio = 1.0;
static unsigned long s_rewind_pops;
static long s_assist_test_tick;
static FILE *s_assist_test_log;
static Dkc1InputPlayback s_assist_test_input;
static void ClearRewind(void);

static Dkc1Msu1 *s_msu1;
static Dkc1StompProbe s_stomp_probe;
static int16_t s_audio_scratch[kAudioScratchFrames * kAudioChannels];
static double s_audio_accumulator;
static unsigned s_audio_preroll_blocks = 2;
static unsigned s_audio_ring_start_threshold = kAudioRingStartFrames;
static unsigned s_audio_last_queued_frames;
static unsigned s_audio_ring_frames;
static unsigned long s_audio_starvations;
static unsigned long s_audio_drops;
static unsigned long long s_audio_internal_underflows;
static int s_audio_started;
static int s_audio_waiting_for_ring = 1;
static int s_audio_collect_stats;
static int s_audio_recovery_requested;
static int s_haptics_enabled = 1;
static int s_running = 1;
static int s_paused;
static int s_step_once;
static int s_fullscreen;
static Dkc1MacFullscreenScaling s_fullscreen_scaling;
static Dkc1GraphicsSettings s_graphics;
static Dkc1DesktopColorFilter s_color_filter;
static uint8_t s_display_pixels[kDkc1VideoMaxWidth * kDkc1VideoHeight * 4];
static int s_input_release_gate;
static void OpenPauseMenu(int graphics_page);

static int s_width;
/* Aspect setting "auto": the source width follows the window's drawable
 * (even, 256..kDkc1VideoMaxWidth columns at the SNES 7:6 pixel aspect), and
 * the picture fills the window instead of integer-scaling inside it. The
 * value shares the saved aspect field with the 4:3/16:10/16:9 presets. */
static int s_aspect_auto;
static int s_auto_width_pending;
/* Sharp-bilinear intermediate: nearest integer prescale, then linear fit. */
static SDL_Texture *s_prescale_texture;
static int s_prescale_width, s_prescale_height;
static int s_presentation_output_width;
static int s_presentation_output_height;
static int s_renderer_vsync;
static int s_display_link_active;
static int s_metal_presenter_active;
/* The OpenGL presenter (windows_graphics.c) draws the upscalers and every
 * CRT filter. Windows always uses it; Linux uses it when an OpenGL 3.3
 * context is available and falls back to SDL_Renderer otherwise. */
static int s_gl_presenter;
static long s_host_frame;
static long s_smoke_test_frames;
/* Test hook, as in the headless runner: DKC1_MODS_CONSOLE runs ';'-separated
 * console commands after host frame DKC1_MODS_CONSOLE_FRAME (default 1) and
 * leaves the console open. Off unless set. */
static long s_console_test_frame;

/* Test hooks for overlay QA (off unless set):
 *   DKC1_MODS_MENU opens the overlay menu at host frame DKC1_MODS_MENU_FRAME
 *   (default 1) and replays u/d/l/r/a/b/x (x = erase); "[text]" types text
 *   into a menu text field.
 *   DKC1_CAPTURE_TICKS="n,m" with DKC1_CAPTURE_PREFIX writes the presented
 *   image as PPM at those host loop iterations (they keep counting while
 *   the menu holds the game). DKC1_TEST_MAX_TICKS quits after that many. */
static long s_menu_test_frame, s_loop_tick;

static void RunMenuTestKeys(void) {
  const char *keys = getenv("DKC1_MODS_MENU");
  if (!keys || !*keys) return;
  if (!Dkc1ModMenuIsOpen()) Dkc1ModMenuOpen();
  for (const char *k = keys; *k; k++) {
    if (*k == '[') {
      char text[128];
      size_t n = strcspn(k + 1, "]");
      if (n >= sizeof text) n = sizeof text - 1;
      memcpy(text, k + 1, n);
      text[n] = 0;
      Dkc1ModMenuText(text);
      k += n + (k[n + 1] == ']' ? 1 : 0);
      continue;
    }
    const int action = *k == 'u' ? kDkc1ModMenuUp : *k == 'd' ? kDkc1ModMenuDown
                     : *k == 'l' ? kDkc1ModMenuLeft : *k == 'r' ? kDkc1ModMenuRight
                     : *k == 'a' ? kDkc1ModMenuAccept : *k == 'b' ? kDkc1ModMenuBack
                     : *k == 'x' ? kDkc1ModMenuErase : -1;
    if (action >= 0) Dkc1ModMenuInput(action);
  }
}

/* SDL renderer presenters: the next presented image, read back as PPM. */
static char s_renderer_capture[PATH_MAX];
static void CaptureRendererOutput(void) {
  if (!s_renderer_capture[0] || !s_renderer) return;
  int w = 0, h = 0;
  uint8_t *rgb = NULL;
  if (SDL_GetRendererOutputSize(s_renderer, &w, &h) == 0 && w > 0 && h > 0)
    rgb = malloc((size_t)w * h * 3);
  if (rgb && SDL_RenderReadPixels(s_renderer, NULL, SDL_PIXELFORMAT_RGB24, rgb, w * 3) == 0) {
    FILE *f = fopen(s_renderer_capture, "wb");
    if (f) {
      fprintf(f, "P6\n%d %d\n255\n", w, h);
      fwrite(rgb, 1, (size_t)w * h * 3, f);
      fclose(f);
      fprintf(stderr, "[capture] %s\n", s_renderer_capture);
    }
  }
  free(rgb);
  s_renderer_capture[0] = 0;
}

static void CaptureTestFrame(void) {
  const char *max_ticks = getenv("DKC1_TEST_MAX_TICKS");
  if (max_ticks && *max_ticks && s_loop_tick >= atol(max_ticks)) s_running = 0;
  const char *ticks = getenv("DKC1_CAPTURE_TICKS");
  const char *prefix = getenv("DKC1_CAPTURE_PREFIX");
  if (!ticks || !*ticks || !prefix || !*prefix) return;
  bool hit = false;
  for (const char *p = ticks; *p;) {
    if (atol(p) == s_loop_tick) hit = true;
    p += strcspn(p, ",");
    if (*p == ',') p++;
  }
  if (!hit) return;
  char path[PATH_MAX];
  snprintf(path, sizeof path, "%s%06ld.ppm", prefix, s_loop_tick);
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fprintf(f, "P6\n%d %d\n255\n", s_width, kDkc1VideoHeight);
  for (int y = 0; y < kDkc1VideoHeight; y++)
    for (int x = 0; x < s_width; x++) {
      const uint8_t *px = s_pixels + ((size_t)y * s_width + x) * 4;
      const uint8_t rgb[3] = {px[2], px[1], px[0]};
      fwrite(rgb, 1, 3, f);
    }
  fclose(f);
  fprintf(stderr, "[capture] %s\n", path);
#ifdef DKC1_GL_PRESENTER
  if (s_gl_presenter) {
    snprintf(path, sizeof path, "%swin_%06ld.ppm", prefix, s_loop_tick);
    Dkc1WindowsGraphicsCaptureNext(path);
  }
#endif
  if (s_renderer && !s_gl_presenter && !s_metal_presenter_active)
    snprintf(s_renderer_capture, sizeof s_renderer_capture, "%swin_%06ld.ppm", prefix,
             s_loop_tick);
}

static void RunConsoleTestCommands(void) {
  const char *console = getenv("DKC1_MODS_CONSOLE");
  if (!console || !*console) return;
  Dkc1ModConsoleOpen();
  char line[128];
  for (const char *p = console; *p;) {
    size_t n = strcspn(p, ";");
    if (n >= sizeof line) n = sizeof line - 1;
    memcpy(line, p, n);
    line[n] = 0;
    Dkc1ModConsoleText(line);
    Dkc1ModConsoleKey(kDkc1ConsoleEnter);
    p += strcspn(p, ";");
    if (*p == ';') p++;
  }
}
static int s_reanchor_pacer;
static double s_present_fps;
static double s_audio_pacing_fps = 60.0;
static char s_status[256] = "ready";
static Dkc1WramDump s_wram_dump;
static Dkc1InputPlayback s_input_playback;
static Dkc1HapticWorker s_haptic_worker;

static int EnvironmentEnabled(const char *name) {
  const char *value = getenv(name);
  return value && *value && *value != '0';
}

/* Run a deterministic input-only route before the first interactive frame.
 * RainbowZ uses this to enter the edited level from a clean power-on state,
 * so Play never depends on a user's quicksave or serialized cartridge state.
 * Normal desktop launches are unchanged when this variable is absent. */
static int RunStartupScript(char *error, size_t error_size) {
  const char *path = getenv("DKC1_STARTUP_SCRIPT");
  if (!path || !*path)
    return 1;
  if (!Dkc1ScriptLoad(path, error, error_size))
    return 0;

  /* Rendering also executes HDMA and the VBlank OAM-port reload. Skipping it
   * during a fast startup misaligns subsequent OAM uploads even though WRAM
   * and VRAM still match the normal frame loop. Use an offscreen buffer until
   * InitVideo creates the window. */
  s_width = Dkc1VideoWidth();
  Dkc1BeginDrawing(s_pixels, (size_t)s_width * 4);

  const long frame_limit = 30000;
  long frames = 0;
  while (!Dkc1ScriptFinished()) {
    Dkc1ScriptOps ops = {0};
    bool failed = false;
    const uint32_t input = Dkc1ScriptNextInput(g_ram, &ops, &failed);
    if (failed) {
      snprintf(error, error_size, "%s", Dkc1ScriptError());
      Dkc1ScriptFree();
      return 0;
    }
    if (ops.checkpoint || ops.state_save || ops.state_load) {
      snprintf(error, error_size,
               "startup routes may contain only input and wait operations");
      Dkc1ScriptFree();
      return 0;
    }
    if (!ops.run_frame)
      continue;
    if (frames++ >= frame_limit) {
      snprintf(error, error_size,
               "startup route exceeded its %ld-frame safety limit",
               frame_limit);
      Dkc1ScriptFree();
      return 0;
    }
    RtlRunFrame(input);
    if (g_fail || !Dkc1LastLleResult()) {
      snprintf(error, error_size,
               "startup route stopped at frame %ld (resume=$%06x)",
               frames, (unsigned)Dkc1ResumePc());
      Dkc1ScriptFree();
      return 0;
    }
    Dkc1DrawPpuFrame();
  }
  Dkc1ScriptFree();
  fprintf(stderr, "startup: completed %s in %ld frames\n", path, frames);
  return 1;
}

static double FramePacerNow(void) {
  return (double)mach_absolute_time();
}

static void FramePacerCpuRelax(void) {
#if defined(__aarch64__) || defined(__arm64__)
  __asm__ volatile("yield");
#elif defined(__x86_64__)
  __asm__ volatile("pause");
#else
  SDL_Delay(0);
#endif
}

/* Sleep on an absolute Mach deadline, retaining the final 1.5 ms for a bounded
 * CPU spin. On Apple Silicon the scheduler can coalesce an otherwise idle
 * main-thread wake by more than the old 250 us margin, which turns an exact
 * display target into alternating short/long Metal submissions. Relative
 * millisecond sleeps still accumulate phase error, so keep the deadline
 * absolute and absorb only the observed final-wake variance here. */
static void FramePacerWaitUntilSpin(double deadline, double frequency,
                                    double spin_seconds) {
  const double spin_ticks = frequency * spin_seconds;
  double now = FramePacerNow();
  if (deadline - now > spin_ticks)
    (void)mach_wait_until((uint64_t)(deadline - spin_ticks));
  while (FramePacerNow() < deadline)
    FramePacerCpuRelax();
}

static void FramePacerWaitUntil(double deadline, double frequency) {
  FramePacerWaitUntilSpin(deadline, frequency, kMacFinalSpinSeconds);
}

static void FramePacerInit(Dkc1FramePacer *pacer) {
  mach_timebase_info_data_t timebase = {0, 0};
  mach_timebase_info(&timebase);
  if (!timebase.numer || !timebase.denom) {
    timebase.numer = 1;
    timebase.denom = 1;
  }
  memset(pacer, 0, sizeof *pacer);
  pacer->frequency = 1000000000.0 * (double)timebase.denom /
                     (double)timebase.numer;
  pacer->ticks_per_frame =
      pacer->frequency / kHostPresentationFramesPerSecond;
  pacer->next_deadline = FramePacerNow() + pacer->ticks_per_frame;
  pacer->estimated_work_ticks = pacer->frequency / 500.0;
  pacer->previous_present = FramePacerNow();
  pacer->title_window_start = pacer->previous_present;
  pacer->interval_min = DBL_MAX;
}

static void FramePacerReanchor(Dkc1FramePacer *pacer, double now) {
  /* next_deadline is the intended scanout boundary, while submission occurs
   * kMacSubmitLeadSeconds earlier. Include that lead when anchoring from the
   * last completed submit so a stall is followed by one normal 16.67 ms
   * interval rather than a short catch-up interval. */
  pacer->next_deadline =
      now + pacer->ticks_per_frame +
      pacer->frequency * kMacSubmitLeadSeconds;
  pacer->previous_present = 0.0;
  pacer->title_window_start = 0.0;
  pacer->title_window_intervals = 0;
  pacer->reanchors++;
}

/* Keep input sampling close to presentation: coarse-wait until the estimated
 * emulation/render workload should begin, then use the exact presentation
 * deadline for the final wait. The estimate rises immediately and decays
 * toward steady state over a short window so a one-off host stall does not
 * create persistent input latency. */
static void FramePacerWaitForWorkWindow(Dkc1FramePacer *pacer) {
  /* Leave six milliseconds beyond the adaptive work estimate. macOS can vary
   * texture upload, title/menu, and compositor preparation cost by more than
   * the old 250 us guard even when the complete frame remains inexpensive;
   * the measured steady-state high-water mark was 6.707 ms while the estimate
   * had decayed to 2.168 ms. The wider guard absorbs that real variance.
   * Starting that work slightly earlier lets the same vsync absorb the
   * variance instead of turning it into a dropped presentation slot. */
  double reserve = pacer->estimated_work_ticks +
                   pacer->frequency * kHostWorkGuardSeconds;
  const double maximum = pacer->ticks_per_frame * 0.75;
  if (reserve > maximum)
    reserve = maximum;
  const double work_deadline = pacer->next_deadline - reserve;
  pacer->last_work_reserve_ticks = reserve;
  /* No busy-wait: waking a little late here only trims the guard above, it
   * does not move the presentation, so the OS sleep alone is precise enough. */
  FramePacerWaitUntilSpin(work_deadline, pacer->frequency, 0.0);
  const double wake_lateness = FramePacerNow() - work_deadline;
  pacer->last_wake_lateness_ticks = wake_lateness;
  if (wake_lateness > pacer->frequency / 500.0 &&
      EnvironmentEnabled("DKC1_FPS_STATS")) {
    fprintf(stderr,
            "[fps-stall] frame=%ld phase=work_wake lateness_ms=%.3f\n",
            s_host_frame + 1,
            wake_lateness * 1000.0 / pacer->frequency);
  }
}

static void FramePacerRecordWork(Dkc1FramePacer *pacer, double work_ticks) {
  const double minimum = pacer->frequency / 2000.0;
  const double maximum = pacer->ticks_per_frame * 0.75;
  pacer->work_sum += work_ticks;
  pacer->last_work_ticks = work_ticks;
  if (work_ticks > pacer->work_max)
    pacer->work_max = work_ticks;
  if (work_ticks > pacer->estimated_work_ticks)
    pacer->estimated_work_ticks = work_ticks;
  else
    pacer->estimated_work_ticks =
        pacer->estimated_work_ticks * 0.9 + work_ticks * 0.1;
  if (pacer->estimated_work_ticks < minimum)
    pacer->estimated_work_ticks = minimum;
  if (pacer->estimated_work_ticks > maximum)
    pacer->estimated_work_ticks = maximum;
  if (work_ticks > pacer->ticks_per_frame &&
      EnvironmentEnabled("DKC1_FPS_STATS")) {
    fprintf(stderr, "[fps-stall] frame=%ld phase=work duration_ms=%.3f\n",
            s_host_frame, work_ticks * 1000.0 / pacer->frequency);
  }
}

static void FramePacerRecordWorkProfile(const Dkc1FramePacer *pacer,
                                        const Dkc1FrameWorkProfile *profile,
                                        double total_ticks) {
  if (!EnvironmentEnabled("DKC1_FPS_STATS") ||
      total_ticks <= pacer->frequency / 125.0)
    return;
  fprintf(stderr,
          "[fps-work] frame=%ld total_ms=%.3f events_ms=%.3f input_ms=%.3f "
          "emulation_ms=%.3f ppu_ms=%.3f diagnostics_ms=%.3f "
          "audio_ms=%.3f title_ms=%.3f\n",
          s_host_frame, total_ticks * 1000.0 / pacer->frequency,
          profile->events * 1000.0 / pacer->frequency,
          profile->input * 1000.0 / pacer->frequency,
          profile->emulation * 1000.0 / pacer->frequency,
          profile->ppu * 1000.0 / pacer->frequency,
          profile->diagnostics * 1000.0 / pacer->frequency,
          profile->audio * 1000.0 / pacer->frequency,
          profile->title * 1000.0 / pacer->frequency);
}

static void DisplayPacerInit(Dkc1DisplayPacer *display) {
  memset(display, 0, sizeof *display);
  display->interval_min = DBL_MAX;
}

static void DisplayPacerRecord(Dkc1DisplayPacer *display,
                               unsigned long long callback_number,
                               double timestamp, double duration) {
  if (display->previous_timestamp > 0.0 &&
      callback_number > display->previous_callback_number) {
    const unsigned long long callback_delta =
        callback_number - display->previous_callback_number;
    const double elapsed = timestamp - display->previous_timestamp;
    const double interval = elapsed / (double)callback_delta;
    if (interval > 0.0 && interval < 0.100) {
      display->interval_count++;
      display->interval_sum += interval;
      if (interval < display->interval_min)
        display->interval_min = interval;
      if (interval > display->interval_max)
        display->interval_max = interval;
      if (interval > 1.0 / 75.0 && interval < 1.0 / 50.0) {
        if (display->callback_interval <= 0.0)
          display->callback_interval = interval;
        else
          display->callback_interval =
              display->callback_interval * 0.95 + interval * 0.05;
        s_audio_pacing_fps = 1.0 / display->callback_interval;
      }
    }
    if (callback_delta > 1) {
      display->skipped_callbacks += callback_delta - 1;
      if (callback_delta >= 4 && s_audio_started)
        s_audio_recovery_requested = 1;
      if (EnvironmentEnabled("DKC1_FPS_STATS")) {
        fprintf(stderr,
                "[display-stall] frame=%ld callbacks_skipped=%llu "
                "elapsed_ms=%.3f callback_duration_ms=%.3f\n",
                s_host_frame + 1, callback_delta - 1,
                elapsed * 1000.0, duration * 1000.0);
      }
    }
  }
  display->previous_timestamp = timestamp;
  display->previous_callback_number = callback_number;
}

static int DisplayPacerWaitForTarget(Dkc1FramePacer *pacer,
                                     Dkc1DisplayPacer *display) {
  for (;;) {
    double timestamp = 0.0;
    double target_timestamp = 0.0;
    double duration = 0.0;
    unsigned long long callback_number = 0;
    const unsigned long long previous_callback_number =
        display->previous_callback_number;
    const double previous_timestamp = display->previous_timestamp;
    if (!Dkc1MacDisplayLinkWait(
            previous_callback_number, 0.050,
            &timestamp, &target_timestamp, &duration, &callback_number)) {
      display->wait_timeouts++;
      if (s_audio_started)
        s_audio_recovery_requested = 1;
      return 0;
    }
    DisplayPacerRecord(display, callback_number, timestamp, duration);
    pacer->next_deadline = target_timestamp * pacer->frequency;
    const double target_lead = pacer->next_deadline - FramePacerNow();
    const double callback_elapsed =
        previous_timestamp > 0.0 &&
                callback_number == previous_callback_number + 1
            ? (timestamp - previous_timestamp) * pacer->frequency
            : pacer->ticks_per_frame;
    const bool short_callback =
        callback_elapsed < pacer->ticks_per_frame * 0.75;
    double work_budget = pacer->estimated_work_ticks;
    if (work_budget > pacer->frequency * kHostWorkGuardSeconds)
      work_budget = pacer->frequency * kHostWorkGuardSeconds;
    const double minimum_target_lead =
        work_budget + pacer->frequency * (kMacSubmitLeadSeconds + 0.001);
    if (!short_callback && target_lead >= minimum_target_lead)
      return 1;
    /* Consume a real ProMotion half-interval or a callback that arrived too
     * late to finish the measured work before the submit lead. A normally
     * spaced 60 Hz callback that was delivered a few milliseconds late still
     * has enough budget and must not be converted into a dropped frame. */
    display->skipped_callbacks++;
    if (EnvironmentEnabled("DKC1_FPS_STATS")) {
      fprintf(stderr,
              "[display-stale] frame=%ld target_lead_ms=%.3f\n",
              s_host_frame + 1, target_lead * 1000.0 / pacer->frequency);
    }
  }
}

static void DisplayPacerPrintStats(const Dkc1DisplayPacer *display) {
  if (!EnvironmentEnabled("DKC1_FPS_STATS") || !s_display_link_active)
    return;
  fprintf(stderr,
          "[display] intervals=%llu fps=%.6f average_interval_ms=%.3f "
          "min_interval_ms=%.3f max_interval_ms=%.3f "
          "skipped_callbacks=%llu wait_timeouts=%llu\n",
          (unsigned long long)display->interval_count,
          display->interval_sum > 0.0
              ? (double)display->interval_count / display->interval_sum : 0.0,
          display->interval_count
              ? display->interval_sum * 1000.0 /
                    (double)display->interval_count : 0.0,
          display->interval_count ? display->interval_min * 1000.0 : 0.0,
          display->interval_max * 1000.0,
          (unsigned long long)display->skipped_callbacks,
          (unsigned long long)display->wait_timeouts);
}

static void PacingLogInit(Dkc1PacingLog *log) {
  memset(log, 0, sizeof *log);
  const char *path = getenv("DKC1_PACING_LOG");
  if (path && *path) {
    log->stream = fopen(path, "wb");
    if (!log->stream)
      fprintf(stderr, "warning: unable to open pacing log: %s\n", path);
    else
      s_audio_collect_stats = 1;
  }
  const char *frame_text = getenv("DKC1_PACING_TEST_STALL_FRAME");
  const char *ms_text = getenv("DKC1_PACING_TEST_STALL_MS");
  if (frame_text && *frame_text && ms_text && *ms_text) {
    char *frame_end = NULL;
    char *ms_end = NULL;
    const long frame = strtol(frame_text, &frame_end, 10);
    const unsigned long milliseconds = strtoul(ms_text, &ms_end, 10);
    if (frame_end && !*frame_end && ms_end && !*ms_end && frame > 0 &&
        milliseconds > 0 && milliseconds <= 1000) {
      log->test_stall_frame = frame;
      log->test_stall_ms = (unsigned)milliseconds;
    }
  }
}

static int PacingLogWriteHeader(Dkc1PacingLog *log,
                                const Dkc1DisplayPacer *display) {
  if (!log->stream)
    return 0;
  if (log->header_written)
    return 1;
  /* The second CADisplayLink callback supplies the first measured interval.
   * Defer the header until then so refresh_hz describes the actual panel
   * cadence rather than the requested preferred rate. */
  if (s_display_link_active && display->interval_count == 0)
    return 0;
  const double refresh_hz = display->callback_interval > 0.0
      ? 1.0 / display->callback_interval
      : kHostPresentationFramesPerSecond;
  fprintf(log->stream,
          "{\"schema\":\"dkc1.pacing.v3\",\"platform\":\"%s\","
          "\"refresh_hz\":%.9f,\"display_hz\":%.9f,"
          "\"clock_source\":\"%s\",\"submit_lead_ms\":%.4f,"
          "\"audio_preroll\":%u,\"audio_ring_start_frames\":%u,"
          "\"test_stall_frame\":%ld,\"test_stall_ms\":%u}\n",
#ifdef _WIN32
          "windows", refresh_hz, refresh_hz, "QueryPerformanceCounter",
#elif defined(__linux__)
          "linux", refresh_hz, refresh_hz, "CLOCK_MONOTONIC",
#else
          "macos", refresh_hz, refresh_hz,
          s_display_link_active ? "CADisplayLink" : "mach_absolute_time",
#endif
          kMacSubmitLeadSeconds * 1000.0,
          s_audio_preroll_blocks, s_audio_ring_start_threshold,
          log->test_stall_frame, log->test_stall_ms);
  log->header_written = 1;
  return 1;
}

static void PacingLogInjectTestStall(Dkc1PacingLog *log, long host_frame) {
  if (!log->test_stall_fired && log->test_stall_ms &&
      host_frame == log->test_stall_frame) {
    log->test_stall_fired = 1;
    SDL_Delay(log->test_stall_ms);
  }
}

static void PacingLogPresented(Dkc1PacingLog *log,
                               const Dkc1FramePacer *pacer,
                               const Dkc1DisplayPacer *display,
                               double work_start, double work_end,
                               double submit,
                               double presented) {
  if (!PacingLogWriteHeader(log, display))
    return;
  const double scale = 1000.0 / pacer->frequency;
  const double present_interval = log->last_present > 0.0
      ? (presented - log->last_present) * scale : 0.0;
  const double submit_interval = log->last_submit > 0.0
      ? (submit - log->last_submit) * scale : 0.0;
  const double submit_error = log->target > 0.0
      ? (submit - log->target) * scale : 0.0;
  const double late = submit_error > 0.0 ? submit_error : 0.0;
  const unsigned long long overruns = s_display_link_active
      ? display->skipped_callbacks + display->wait_timeouts
      : pacer->long_intervals;
  fprintf(log->stream,
          "{\"frame\":%ld,\"work_ms\":%.4f,\"wait_ms\":%.4f,"
          "\"late_ms\":%.4f,\"present_interval_ms\":%.4f,"
          "\"submit_interval_ms\":%.4f,\"submit_error_ms\":%.4f,"
          "\"present_ms\":%.4f,\"setup_ms\":%.4f,"
          "\"emulation_ms\":%.4f,\"render_ms\":%.4f,"
          "\"diagnostics_ms\":%.4f,\"audio_ms\":%.4f,"
          "\"audio_queued_frames\":%u,\"audio_starvations\":%lu,"
          "\"audio_drops\":%lu,\"audio_ring_frames\":%u,"
          "\"audio_internal_underflows\":%llu,\"overruns\":%llu,"
          "\"audio_ratio\":%.8f,\"audio_fill_average\":%.3f,\"audio_target_frames\":%.1f}\n",
          s_host_frame, (work_end - work_start) * scale, log->wait_ms,
          late, present_interval, submit_interval, submit_error,
          (presented - submit) * scale, log->setup_ms,
          log->emulation_ms, log->render_ms, log->diagnostics_ms,
          log->audio_ms, s_audio_last_queued_frames,
          s_audio_starvations, s_audio_drops, s_audio_ring_frames,
          s_audio_internal_underflows, overruns, s_audio_ratio,
          s_audio_fill_average, s_audio_target_frames);
  log->last_submit = submit;
  log->last_present = presented;
  if ((s_host_frame % 60) == 0)
    fflush(log->stream);
}

static void PacingLogClose(Dkc1PacingLog *log) {
  if (log->stream) {
    fflush(log->stream);
    fclose(log->stream);
    log->stream = NULL;
  }
  s_audio_collect_stats = 0;
}

static void FramePacerRecordPresent(Dkc1FramePacer *pacer, double now) {
  pacer->presented_frames++;
  if (pacer->previous_present > 0.0) {
    const double interval = now - pacer->previous_present;
    pacer->interval_count++;
    pacer->interval_sum += interval;
    if (interval < pacer->interval_min)
      pacer->interval_min = interval;
    if (interval > pacer->interval_max)
      pacer->interval_max = interval;
    if (interval > pacer->ticks_per_frame * 1.25)
      pacer->long_intervals++;
    if (interval > pacer->ticks_per_frame * 1.25 &&
        EnvironmentEnabled("DKC1_FPS_STATS")) {
      fprintf(stderr,
              "[fps-stall] frame=%ld phase=present_interval duration_ms=%.3f "
              "work_ms=%.3f reserve_ms=%.3f wake_late_ms=%.3f "
              "present_wait_ms=%.3f deadline_late_ms=%.3f\n",
              s_host_frame, interval * 1000.0 / pacer->frequency,
              pacer->last_work_ticks * 1000.0 / pacer->frequency,
              pacer->last_work_reserve_ticks * 1000.0 / pacer->frequency,
              pacer->last_wake_lateness_ticks * 1000.0 / pacer->frequency,
              pacer->last_present_wait_ticks * 1000.0 / pacer->frequency,
              (now - pacer->next_deadline) * 1000.0 / pacer->frequency);
    }
    if (pacer->title_window_start <= 0.0)
      pacer->title_window_start = pacer->previous_present;
    pacer->title_window_intervals++;
    if (pacer->title_window_intervals >= 30) {
      s_present_fps =
          (double)pacer->title_window_intervals * pacer->frequency /
          (now - pacer->title_window_start);
      pacer->title_window_start = now;
      pacer->title_window_intervals = 0;
    }
  } else {
    pacer->title_window_start = now;
  }
  pacer->previous_present = now;
}

static void FramePacerRecordPresentWait(Dkc1FramePacer *pacer,
                                        double present_wait_ticks) {
  pacer->present_wait_count++;
  pacer->present_wait_sum += present_wait_ticks;
  pacer->last_present_wait_ticks = present_wait_ticks;
  if (present_wait_ticks > pacer->present_wait_max)
    pacer->present_wait_max = present_wait_ticks;
  if (present_wait_ticks > pacer->ticks_per_frame * 1.25 &&
      EnvironmentEnabled("DKC1_FPS_STATS")) {
    fprintf(stderr,
            "[fps-stall] frame=%ld phase=render_present duration_ms=%.3f\n",
            s_host_frame,
            present_wait_ticks * 1000.0 / pacer->frequency);
  }
}

static void FramePacerAdvance(Dkc1FramePacer *pacer, double presented_at,
                              int force_reanchor) {
  const double lateness = presented_at - pacer->next_deadline;
  if (lateness >= pacer->ticks_per_frame * 3.0 && s_audio_started)
    s_audio_recovery_requested = 1;
  if (force_reanchor || lateness > pacer->frequency / 500.0)
    FramePacerReanchor(pacer, presented_at);
  else
    pacer->next_deadline += pacer->ticks_per_frame;
}

static void FramePacerPrintStats(const Dkc1FramePacer *pacer) {
  if (!EnvironmentEnabled("DKC1_FPS_STATS"))
    return;
  const double active_seconds = pacer->interval_sum / pacer->frequency;
  fprintf(stderr,
          "[fps] frames=%llu active_seconds=%.6f fps=%.3f target=%.6f "
          "average_interval_ms=%.3f min_interval_ms=%.3f "
          "max_interval_ms=%.3f long_intervals=%llu reanchors=%llu "
          "average_work_ms=%.3f max_work_ms=%.3f "
          "average_present_wait_ms=%.3f max_present_wait_ms=%.3f\n",
          (unsigned long long)pacer->presented_frames, active_seconds,
          active_seconds > 0.0
              ? (double)pacer->interval_count / active_seconds : 0.0,
          kHostPresentationFramesPerSecond,
          pacer->interval_count
              ? pacer->interval_sum * 1000.0 /
                    (pacer->frequency * (double)pacer->interval_count) : 0.0,
          pacer->interval_count
              ? pacer->interval_min * 1000.0 / pacer->frequency : 0.0,
          pacer->interval_max * 1000.0 / pacer->frequency,
          (unsigned long long)pacer->long_intervals,
          (unsigned long long)pacer->reanchors,
          pacer->presented_frames
              ? pacer->work_sum * 1000.0 /
                    (pacer->frequency * (double)pacer->presented_frames) : 0.0,
          pacer->work_max * 1000.0 / pacer->frequency,
          pacer->present_wait_count
              ? pacer->present_wait_sum * 1000.0 /
                    (pacer->frequency * (double)pacer->present_wait_count) : 0.0,
          pacer->present_wait_max * 1000.0 / pacer->frequency);
}

static void ShowError(const char *title, const char *message) {
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, message, s_window);
  fprintf(stderr, "%s: %s\n", title, message);
}

static const char *LayerName(uint8_t mask) {
  switch (mask) {
    case 0x01: return "BG1";
    case 0x02: return "BG2";
    case 0x04: return "BG3";
    case 0x10: return "OBJ";
    default: return "composite";
  }
}

static const char *AspectName(Dkc1VideoAspect aspect) {
  if (s_aspect_auto || aspect == kDkc1VideoAspectCustom)
#ifdef DKC1_MOBILE
    return "19.5:9";
#else
    return "auto";
#endif
  switch (aspect) {
    case kDkc1VideoAspect16x10: return "16:10";
    case kDkc1VideoAspect16x9: return "16:9";
    default: return "4:3";
  }
}

static void UpdateWindowTitle(void) {
  if (!s_window)
    return;
  char title[512];
  if (!EnvironmentEnabled("DKC1_LIVE_TITLE")) {
    snprintf(title, sizeof title,
             "Banana Slamma %s | %s | %s | %s | %s",
             DKC1_BUILD_COMMIT, s_paused ? "PAUSED" : "running",
             AspectName(Dkc1VideoGetAspect()),
             LayerName(Dkc1DebugLayerMask()), s_status);
  } else if (s_present_fps > 0.0) {
    snprintf(title, sizeof title,
             "Banana Slamma %s | frame %ld | %.1f FPS | %s | %s | %s | %s",
             DKC1_BUILD_COMMIT, s_host_frame, s_present_fps,
             s_paused ? "PAUSED" : "running",
             AspectName(Dkc1VideoGetAspect()),
             LayerName(Dkc1DebugLayerMask()), s_status);
  } else {
    snprintf(title, sizeof title,
             "Banana Slamma %s | frame %ld | %s | %s | %s | %s",
             DKC1_BUILD_COMMIT, s_host_frame,
             s_paused ? "PAUSED" : "running",
             AspectName(Dkc1VideoGetAspect()),
             LayerName(Dkc1DebugLayerMask()), s_status);
  }
  SDL_SetWindowTitle(s_window, title);
}

static void UpdateTitle(void) {
#ifdef _WIN32
  Dkc1WindowsUpdateHapticsMenu(s_haptics_enabled);
#endif
  UpdateWindowTitle();
  Dkc1MacUpdateMenuState(s_paused, s_fullscreen,
                         s_fullscreen_scaling,
                         Dkc1VideoGetAspect(), Dkc1VideoGetEdgePolicy(),
                         Dkc1DebugLayerMask(),
                         Dkc1DebugProvenanceOverlay(), s_msu1 != NULL,
                         0, 0,  /* Baby Kong removed from the Mods menu */
                         Dkc1DixieIsVariant() || Dkc1DixieSavedEnabled());
  Dkc1MacUpdateGraphicsMenuState(s_graphics.display,s_graphics.upscaler,s_graphics.screen);
}

static char *ConfiguredMusicPackPath(void) {
  if (EnvironmentEnabled("DKC1_MSU1_DISABLE"))
    return NULL;
  const char *configured = getenv("DKC1_MSU1_PACK");
  if (configured && *configured) {
    size_t size = strlen(configured) + 1;
    char *copy = malloc(size);
    if (copy)
      memcpy(copy, configured, size);
    return copy;
  }
  return Dkc1MacSavedMsu1();
}

static uint16_t ReadWram16(size_t address) {
  return (uint16_t)(g_ram[address] | ((uint16_t)g_ram[address + 1] << 8));
}

static void ObserveMsu1MusicState(void) {
  if (!s_msu1)
    return;
  const unsigned previous_track = Dkc1Msu1CurrentTrack(s_msu1);
  Dkc1Msu1ObserveMusicState(s_msu1, ReadWram16(0x0521),
                            ReadWram16(0x051d));
  const unsigned current_track = Dkc1Msu1CurrentTrack(s_msu1);
  if (current_track == previous_track)
    return;
  if (current_track) {
    fprintf(stderr, "msu1: playing track %u (DKC music $%02x)\n",
            current_track, ReadWram16(0x0521));
    snprintf(s_status, sizeof s_status, "MSU-1 track %u | %s",
             current_track,
             s_haptics_enabled ? "controller stomp haptics on" : "haptics off");
  } else {
    fprintf(stderr, "msu1: stopped\n");
    snprintf(s_status, sizeof s_status, "MSU-1 waiting for music cue | %s",
             s_haptics_enabled ? "controller stomp haptics on" : "haptics off");
  }
}

static int ResolveRomPath(int argc, char **argv, char output[PATH_MAX]) {
  const char *candidate = argc > 1 ? argv[1] : getenv("DKC1_ROM");
  char *picked = NULL;
  if (!candidate || !*candidate) {
    picked = Dkc1MacChooseRom();
    candidate = picked;
  }
  if (!candidate) {
    output[0] = 0;
    return 0;
  }
  char *resolved = realpath(candidate, output);
  if (!resolved)
    snprintf(output, PATH_MAX, "%s", candidate);
  free(picked);
  return output[0] != 0;
}

static void PrepareUserDirectory(void) {
  const char *override=getenv("DKC1_USER_DIR");
  char *path=override && *override ? SDL_strdup(override) : SDL_GetPrefPath("Flat2VR", "DKC1Recomp");
  if (!path)
    return;
  mkdir(path,0755);
  if (chdir(path) != 0)
    fprintf(stderr, "warning: could not use app data directory: %s\n", path);
  SDL_free(path);
  mkdir("build", 0755);
  mkdir("build/tier2", 0755);
  if (!getenv("SNESRECOMP_TIER2_DIR") &&
      !getenv("SNESRECOMP_TIER2_MANIFEST"))
    setenv("SNESRECOMP_TIER2_DIR", "build/tier2", 0);
}

static int PresentationWidth(void) {
  return (s_width * kSnesPixelAspectNumerator +
          kSnesPixelAspectDenominator / 2) /
         kSnesPixelAspectDenominator;
}

static void ApplyPresentationGeometryScaleMode(void) {
  if (!s_texture)
    return;
  /* Retain exact source pixels. Smooth avoids differently sized output
   * columns at a fractional Retina scale; Pixel Sharp keeps hard nearest-
   * neighbor edges. This preference changes only the host sampler. */
  (void)SDL_SetTextureScaleMode(
      s_texture,
      (s_fullscreen || s_aspect_auto) &&
              s_fullscreen_scaling != kDkc1MacFullscreenPixelSharp
          ? SDL_ScaleModeLinear
          : SDL_ScaleModeNearest);
}

static void ApplyPresentationGeometry(void) {
  if (s_gl_presenter)
    return; /* OpenGL fits the live drawable each frame, preserving SNES PAR. */
  s_presentation_output_width = 0;
  s_presentation_output_height = 0;
  if (s_metal_presenter_active) {
    Dkc1MacMetalPresenterSetGeometry(PresentationWidth(), s_fullscreen);
    Dkc1MacMetalPresenterSetScaling(s_fullscreen_scaling);
    Dkc1MacMetalPresenterSetGraphics(&s_graphics);
  }
  ApplyPresentationGeometryScaleMode();
  if (s_fullscreen || s_aspect_auto) {
    /* macOS fullscreen Spaces resize asynchronously. Use the live drawable
     * as a 1:1 logical target, then fit the texture explicitly in Present().
     * This prevents SDL from retaining the previous integer-sized viewport. */
    SDL_RenderSetLogicalSize(s_renderer, 0, 0);
    SDL_RenderSetIntegerScale(s_renderer, SDL_FALSE);
    SDL_RenderSetScale(s_renderer, 1.0f, 1.0f);
    SDL_RenderSetViewport(s_renderer, NULL);
    if (SDL_GetRendererOutputSize(s_renderer, &s_presentation_output_width,
                                  &s_presentation_output_height) == 0 &&
        s_presentation_output_width > 0 &&
        s_presentation_output_height > 0)
      return;
  }
  SDL_RenderSetLogicalSize(s_renderer, PresentationWidth(),
                           kDkc1VideoHeight);
  SDL_RenderSetIntegerScale(s_renderer, SDL_TRUE);
}

static void ApplyWindowedSize(void) {
  SDL_SetWindowSize(s_window, PresentationWidth() * s_graphics.window_scale,
                    kDkc1VideoHeight * s_graphics.window_scale);
}

/* ---- Graphics API (kDkc1Api*, docs/GRAPHICS_API.md) ----------------------- */

static const struct {
  const char *label;
  const char *sdl_driver; /* SDL_HINT_RENDER_DRIVER value; NULL: a presenter */
  const char *env;        /* DKC1_GRAPHICS_API name */
} kApis[kDkc1ApiCount] = {
    [kDkc1ApiAuto] = {"Auto", NULL, "auto"},
#ifdef DKC1_MOBILE
    [kDkc1ApiOpenGl33] = {"OpenGL ES 3", NULL, "opengl33"},
#else
    [kDkc1ApiOpenGl33] = {"OpenGL 3.3", NULL, "opengl33"},
#endif
    [kDkc1ApiDirect3D11] = {"Direct3D 11", "direct3d11", "d3d11"},
    [kDkc1ApiDirect3D12] = {"Direct3D 12", "direct3d12", "d3d12"},
    [kDkc1ApiDirect3D9] = {"Direct3D 9", "direct3d", "d3d9"},
    [kDkc1ApiOpenGl21] = {"OpenGL 2.1", "opengl", "opengl"},
    [kDkc1ApiOpenGles2] = {"OpenGL ES 2", "opengles2", "gles2"},
    [kDkc1ApiMetal] = {"Metal", "metal", "metal"},
    [kDkc1ApiSoftware] = {"Software", "software", "software"},
};
static int s_active_api = kDkc1ApiAuto; /* what this run ended up using */

static bool SdlHasRenderDriver(const char *name) {
  const int count = SDL_GetNumRenderDrivers();
  for (int i = 0; i < count; i++) {
    SDL_RendererInfo info;
    if (SDL_GetRenderDriverInfo(i, &info) == 0 && info.name &&
        strcmp(info.name, name) == 0)
      return true;
  }
  return false;
}

/* Offered on this machine: the presenter this platform has, and every SDL
 * renderer compiled into this SDL build. */
static bool ApiAvailable(int api) {
  if (api == kDkc1ApiAuto) return true;
  if (api == kDkc1ApiOpenGl33) {
#ifdef DKC1_GL_PRESENTER
    return true;
#else
    return false;
#endif
  }
#ifdef _WIN32
  /* SDL's OpenGL ES 2 renderer needs ANGLE's DLLs on Windows; not shipped. */
  if (api == kDkc1ApiOpenGles2) return false;
#endif
  return api > kDkc1ApiAuto && api < kDkc1ApiCount && kApis[api].sdl_driver &&
         SdlHasRenderDriver(kApis[api].sdl_driver);
}

/* DKC1_GRAPHICS_API=name overrides the saved choice for this run. */
static int RequestedApi(void) {
#ifdef DKC1_MOBILE
  return kDkc1ApiAuto; /* an older saved choice must not stick on a phone */
#endif
  const char *env = getenv("DKC1_GRAPHICS_API");
  if (env && *env) {
    for (int i = 0; i < kDkc1ApiCount; i++)
      if (SDL_strcasecmp(env, kApis[i].env) == 0) return i;
    fprintf(stderr, "[video] unknown DKC1_GRAPHICS_API=%s; using auto\n", env);
    return kDkc1ApiAuto;
  }
  return s_graphics.graphics_api;
}

/* One SDL renderer with the given driver (NULL: SDL's own choice). */
static SDL_Renderer *CreateSdlRenderer(const char *driver, Uint32 flags) {
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver ? driver : "");
  SDL_Renderer *r = SDL_CreateRenderer(s_window, -1, flags);
  if (!r && (flags & SDL_RENDERER_PRESENTVSYNC)) {
    fprintf(stderr, "warning: %s vsync unavailable: %s\n",
            driver ? driver : "renderer", SDL_GetError());
    r = SDL_CreateRenderer(s_window, -1, flags & ~(Uint32)SDL_RENDERER_PRESENTVSYNC);
  }
  return r;
}

static int ApiOfRenderer(SDL_Renderer *r) {
  SDL_RendererInfo info;
  if (SDL_GetRendererInfo(r, &info) != 0 || !info.name) return kDkc1ApiAuto;
  for (int i = 0; i < kDkc1ApiCount; i++)
    if (kApis[i].sdl_driver && strcmp(kApis[i].sdl_driver, info.name) == 0) return i;
  return kDkc1ApiAuto;
}

static bool InitVideo(void) {
  const int api = RequestedApi();
  if (api != kDkc1ApiAuto && !ApiAvailable(api))
    fprintf(stderr, "[video] %s is not available here; using auto\n", kApis[api].label);
  const int want = ApiAvailable(api) ? api : kDkc1ApiAuto;
  /* The OpenGL 3.3 presenter needs an OpenGL window; SDL's renderers make
   * the window they need themselves. */
  const bool want_gl33 = (want == kDkc1ApiAuto || want == kDkc1ApiOpenGl33)
#ifdef __linux__
                         && !EnvironmentEnabled("DKC1_SDL_RENDERER")
#endif
      ;
  (void)want_gl33;
  const int window_width = PresentationWidth() * s_graphics.window_scale;
  const int window_height = kDkc1VideoHeight * s_graphics.window_scale;
  s_window = SDL_CreateWindow(
      "Banana Slamma", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
      window_width, window_height,
      SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE
#ifdef _WIN32
      | (want_gl33 ? SDL_WINDOW_OPENGL : 0)
      | (EnvironmentEnabled("DKC1_SMOKE_TEST_HIDDEN") ? SDL_WINDOW_HIDDEN : 0)
#elif defined(DKC1_MOBILE)
      | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS
      | (want_gl33 ? SDL_WINDOW_OPENGL : 0)
#elif defined(__linux__)
      | (want_gl33 ? SDL_WINDOW_OPENGL : 0)
#endif
      );
  if (!s_window)
    return false;
#ifdef _WIN32
  Dkc1WindowsAttach(s_window);
#endif
#ifdef DKC1_GL_PRESENTER
  if (want_gl33) {
    if (Dkc1WindowsGraphicsInit(s_window)) {
      s_gl_presenter = 1;
      s_active_api = kDkc1ApiOpenGl33;
      fprintf(stderr, "[video] graphics API: OpenGL 3.3\n");
      return true;
    }
    /* Old or basic graphics (no OpenGL 3.3): fall back to SDL's renderers,
     * without the CRT and reconstruct filters, instead of failing. */
    fprintf(stderr, "[gl-graphics] OpenGL 3.3 presenter unavailable; using "
                    "SDL_Renderer without CRT filters\n");
  }
#endif

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
  /* The fixed Mach clock is the default and sole presentation authority.
   * SDL's blocking Metal vsync is retained only as an explicit diagnostic;
   * the macOS compositor still prevents direct-scanout tearing. */
  const int request_vsync =
      EnvironmentEnabled("DKC1_KEEP_RENDERER_VSYNC") &&
      !EnvironmentEnabled("DKC1_DISABLE_VSYNC");
  const Uint32 renderer_flags =
      SDL_RENDERER_ACCELERATED |
      (request_vsync ? SDL_RENDERER_PRESENTVSYNC : 0);
  const char *driver = kApis[want].sdl_driver;
  if (driver) {
    s_renderer = CreateSdlRenderer(
        driver, want == kDkc1ApiSoftware ? SDL_RENDERER_SOFTWARE : renderer_flags);
    if (!s_renderer)
      fprintf(stderr, "[video] %s failed (%s); trying the others\n",
              kApis[want].label, SDL_GetError());
  }
  /* Auto, or the chosen one failed: newest first, down to the CPU. */
  static const char *const kFallback[] = {
#ifdef _WIN32
      "direct3d11", "direct3d", "opengl",
#elif defined(DKC1_IOS)
      "metal", "opengles2",
#elif defined(__APPLE__)
      "metal", "opengl",
#else
      "opengl", "opengles2",
#endif
  };
  for (size_t i = 0; !s_renderer && i < sizeof kFallback / sizeof *kFallback; i++)
    if (SdlHasRenderDriver(kFallback[i]))
      s_renderer = CreateSdlRenderer(kFallback[i], renderer_flags);
  if (!s_renderer)
    s_renderer = CreateSdlRenderer(NULL, renderer_flags);
  if (!s_renderer)
    s_renderer = CreateSdlRenderer("software", SDL_RENDERER_SOFTWARE);
  if (!s_renderer)
    return false;
  s_active_api = ApiOfRenderer(s_renderer);
  /* SDL2 quietly tries its other renderers when the hinted one fails. */
  if (driver && s_active_api != want)
    fprintf(stderr, "[video] %s could not start here; fell back\n", kApis[want].label);
  fprintf(stderr, "[video] graphics API: %s\n",
          s_active_api != kDkc1ApiAuto ? kApis[s_active_api].label : "SDL renderer");

  if (EnvironmentEnabled("DKC1_FPS_STATS")) {
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(s_renderer, &info) == 0) {
      s_renderer_vsync =
          (info.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
      fprintf(stderr, "[fps-renderer] name=%s accelerated=%d vsync=%d\n",
              info.name ? info.name : "unknown",
              (info.flags & SDL_RENDERER_ACCELERATED) != 0,
              s_renderer_vsync);
    }
  } else {
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(s_renderer, &info) == 0)
      s_renderer_vsync =
          (info.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
  }

  s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_ARGB8888,
                                SDL_TEXTUREACCESS_STREAMING, s_width,
                                kDkc1VideoHeight);
  if (!s_texture)
    return false;
  SDL_SetTextureBlendMode(s_texture, SDL_BLENDMODE_NONE);
  ApplyPresentationGeometry();
  SDL_SetRenderDrawColor(s_renderer, 0, 0, 0, 255);
  return true;
}

static void InitDisplayLink(void) {
#ifdef _WIN32
  return; /* QPC owns emulation cadence; Windows uses the OpenGL presenter. */
#elif defined(__linux__)
  return; /* CLOCK_MONOTONIC owns cadence; Linux presents with SDL_Renderer. */
#elif defined(DKC1_IOS)
  return; /* iOS presents with SDL's Metal renderer; mach time paces. */
#else
  SDL_SysWMinfo window_info;
  SDL_VERSION(&window_info.version);
  const int have_native_window =
      SDL_GetWindowWMInfo(s_window, &window_info) != 0;
  if (!EnvironmentEnabled("DKC1_DISABLE_METAL_PRESENTER")) {
    if (!have_native_window) {
      fprintf(stderr,
              "warning: native window unavailable for Metal presenter: %s\n",
              SDL_GetError());
    } else {
      s_metal_presenter_active = Dkc1MacMetalPresenterStart(
          window_info.info.cocoa.window, kMacNativeDisplayFramesPerSecond,
          s_fullscreen_scaling, s_fullscreen);
    }
  }
  const int request_display_link =
      !s_metal_presenter_active &&
      EnvironmentEnabled("DKC1_USE_DISPLAY_LINK_PACING") &&
      !EnvironmentEnabled("DKC1_DISABLE_DISPLAY_LINK");
  if (request_display_link) {
    if (!have_native_window) {
      fprintf(stderr,
              "warning: native window unavailable for display link: %s\n",
              SDL_GetError());
    } else {
      s_display_link_active =
          Dkc1MacDisplayLinkStart(window_info.info.cocoa.window,
                                  kHostPresentationFramesPerSecond);
    }
  }
  if (s_display_link_active && s_renderer_vsync &&
      !EnvironmentEnabled("DKC1_KEEP_RENDERER_VSYNC")) {
    /* CADisplayLink is the opted-in scanout authority. A second blocking-vsync gate in
     * SDL can quantize an otherwise timely Metal submission onto the following
     * refresh. macOS remains composited; disabling this wait does not permit
     * direct scanout tearing. */
    if (SDL_RenderSetVSync(s_renderer, 0) == 0) {
      s_renderer_vsync = 0;
    } else {
      fprintf(stderr, "warning: unable to disable renderer vsync: %s\n",
              SDL_GetError());
    }
  }
  if (EnvironmentEnabled("DKC1_FPS_STATS")) {
    fprintf(stderr,
            "[metal-presenter] active=%d requested_hz=%.6f\n",
            s_metal_presenter_active,
            kMacNativeDisplayFramesPerSecond);
    fprintf(stderr, "[display-link] active=%d requested_fps=%.6f\n",
            s_display_link_active, kHostPresentationFramesPerSecond);
    fprintf(stderr, "[display-authority] display_link=%d renderer_vsync=%d\n",
            s_display_link_active, s_renderer_vsync);
  }
#endif
}

/* Width in source columns needed to fill an output of w x h device pixels
 * at the SNES 7:6 pixel aspect, before clamping to the supported range. */
static double AutoNeededWidth(int w, int h) {
  const uint32_t *footer; int footer_width;
  const int rows = kDkc1VideoHeight + Dkc1ModsFooter(&footer, &footer_width);
  return (double)w / h * rows * kSnesPixelAspectDenominator /
         kSnesPixelAspectNumerator;
}

static int s_sides_width; /* the source width to go back to; 0: no strips */

#ifdef DKC1_MOBILE
/* Phones use a fixed modern-phone shape instead of following the screen:
 * 19.5:9 (iPhone X and later) with SNES 8:7 pixels is 224 * 19.5/9 * 7/8 =
 * 424.7, rounded down to an even 424 columns. Other screens get thin bars. */
enum { kDkc1Mobile195x9Width = 424 };
#endif

static int AutoRenderWidth(void) {
  if (s_sides_width) return kDkc1VideoNativeWidth;
#ifdef DKC1_MOBILE
  return kDkc1Mobile195x9Width;
#endif
  int w = 0, h = 0;
  if (s_gl_presenter)
    SDL_GL_GetDrawableSize(s_window, &w, &h);
  else if (!s_renderer || SDL_GetRendererOutputSize(s_renderer, &w, &h) != 0)
    return s_width;
  if (w <= 0 || h <= 0)
    return s_width;
  /* Round up to an even width: at most one column per side is cropped. */
  int width = 2 * (int)ceil(AutoNeededWidth(w, h) / 2.0);
  if (width < kDkc1VideoNativeWidth) width = kDkc1VideoNativeWidth;
  if (width > kDkc1VideoMaxWidth) width = kDkc1VideoMaxWidth;
  return width;
}

/* ---- Touch controls (dkc1_touch.c) --------------------------------------- */

/* The surface the controls are laid out on: the GL drawable or the SDL
 * renderer's output, in pixels. The Metal presenter has none (no touch). */
static bool TouchOutputSize(int *w, int *h) {
  *w = *h = 0;
#ifdef DKC1_GL_PRESENTER
  if (s_gl_presenter) {
    SDL_GL_GetDrawableSize(s_window, w, h);
    return *w > 0 && *h > 0;
  }
#endif
  if (s_metal_presenter_active || !s_renderer) return false;
  return SDL_GetRendererOutputSize(s_renderer, w, h) == 0 && *w > 0 && *h > 0;
}

/* Lays the controls out on a w x h pixel surface; on iOS they keep clear of
 * the safe-area insets (points, scaled to the surface's pixels). */
static void TouchLayout(int w, int h) {
#ifdef DKC1_MOBILE
  float inset[4];
  int ww = 0, wh = 0;
  SDL_GetWindowSize(s_window, &ww, &wh);
#ifdef DKC1_IOS
  const int have = Dkc1IosSafeAreaInsets(s_window, inset);
#else
  const int have = Dkc1AndroidSafeAreaInsets(inset);
#endif
  if (ww > 0 && wh > 0 && have) {
    const float sx = (float)w / ww, sy = (float)h / wh;
    Dkc1TouchSetInsets((int)lroundf(inset[0] * sx), (int)lroundf(inset[1] * sy),
                       (int)lroundf(inset[2] * sx), (int)lroundf(inset[3] * sy));
  }
#endif
  Dkc1TouchSetLayout(w, h);
}

static void TouchFinger(const SDL_TouchFingerEvent *f, Uint32 type) {
  int w, h;
  if (!TouchOutputSize(&w, &h)) return;
  TouchLayout(w, h);
  const float x = f->x * w, y = f->y * h;
  const double t = f->timestamp / 1000.0;
  if (type == SDL_FINGERDOWN) Dkc1TouchFingerDown((int64_t)f->fingerId, x, y, t);
  else if (type == SDL_FINGERMOTION) Dkc1TouchFingerMove((int64_t)f->fingerId, x, y, t);
  else Dkc1TouchFingerUp((int64_t)f->fingerId, x, y, t);
}

/* Tests: DKC1_TOUCH_TEST="TICK:EVENT:X:Y[:FINGER],..." pushes finger
 * events at loop ticks (EVENT d down, m move, u up; X and Y 0..1 of the
 * window; FINGER defaults to 1). Off unless set. */
static void RunTouchTestEvents(void) {
  const char *spec = getenv("DKC1_TOUCH_TEST");
  if (!spec || !*spec) return;
  for (const char *p = spec; *p;) {
    long tick = 0, finger = 1;
    char kind = 0;
    float x = 0, y = 0;
    const int got = sscanf(p, "%ld:%c:%f:%f:%ld", &tick, &kind, &x, &y, &finger);
    if (got >= 4 && tick == s_loop_tick) {
      SDL_Event e;
      SDL_zero(e);
      e.type = kind == 'd' ? SDL_FINGERDOWN : kind == 'u' ? SDL_FINGERUP : SDL_FINGERMOTION;
      e.tfinger.timestamp = SDL_GetTicks();
      e.tfinger.fingerId = finger;
      e.tfinger.x = x;
      e.tfinger.y = y;
      e.tfinger.pressure = 1;
      SDL_PushEvent(&e);
    }
    p += strcspn(p, ",");
    if (*p == ',') p++;
  }
}

/* With the overlay menu open the touch cross and buttons drive it: a new
 * press of a direction moves, A accepts, B or Start goes back, MENU closes. */
static void OverlayMenuInput(int action);
static void TouchMenuStep(void) {
  static uint32_t previous;
  const uint32_t held = Dkc1TouchButtons();
  const uint32_t pressed = held & ~previous;
  previous = held;
  if (!Dkc1ModMenuIsOpen()) return; /* in the game PollInput reads them */
  if (Dkc1TouchTakeMenu()) {
    OverlayMenuInput(kDkc1ModMenuBack);
    return;
  }
  if (!pressed) return;
  static const struct { uint32_t bit; int action; } map[] = {
      {0x010, kDkc1ModMenuUp}, {0x020, kDkc1ModMenuDown}, {0x040, kDkc1ModMenuLeft},
      {0x080, kDkc1ModMenuRight}, {0x100, kDkc1ModMenuAccept}, {0x001, kDkc1ModMenuBack},
      {0x008, kDkc1ModMenuBack}};
  for (size_t i = 0; i < sizeof map / sizeof *map; i++)
    if (pressed & map[i].bit) {
      OverlayMenuInput(map[i].action);
      return;
    }
}

/* SDL renderer path: one texture per picture, tinted by colour/alpha mod. */
static SDL_Texture *s_touch_textures[kDkc1TouchImageCount];
static SDL_Texture *TouchTexture(int image) {
  if (s_touch_textures[image]) return s_touch_textures[image];
  const Dkc1TouchImage *im = Dkc1TouchImageGet(image);
  if (!im) return NULL;
  SDL_Texture *t = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_STATIC, im->w, im->h);
  if (!t) return NULL;
  SDL_UpdateTexture(t, NULL, im->px, im->w * 4);
  SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
  SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
  s_touch_textures[image] = t;
  return t;
}

static void DrawTouchRenderer(void) {
  int w, h;
  if (!TouchOutputSize(&w, &h)) return;
  TouchLayout(w, h);
  Dkc1TouchQuad q[kDkc1TouchMaxQuads];
  const int n = Dkc1TouchQuads(q, kDkc1TouchMaxQuads);
  if (!n) return;
  int lw = 0, lh = 0;
  SDL_RenderGetLogicalSize(s_renderer, &lw, &lh);
  if (lw) SDL_RenderSetLogicalSize(s_renderer, 0, 0);
  for (int i = 0; i < n; i++) {
    SDL_Texture *t = TouchTexture(q[i].image);
    const Dkc1TouchImage *im = Dkc1TouchImageGet(q[i].image);
    if (!t || !im) continue;
    SDL_SetTextureColorMod(t, (Uint8)(q[i].r * 255), (Uint8)(q[i].g * 255), (Uint8)(q[i].b * 255));
    SDL_SetTextureAlphaMod(t, (Uint8)(q[i].alpha * 255));
    const SDL_Rect src = {(int)(q[i].u0 * im->w), (int)(q[i].v0 * im->h),
                          (int)((q[i].u1 - q[i].u0) * im->w), (int)((q[i].v1 - q[i].v0) * im->h)};
    const SDL_FRect dst = {q[i].x0, q[i].y0, q[i].x1 - q[i].x0, q[i].y1 - q[i].y0};
    SDL_RenderCopyF(s_renderer, t, &src, &dst);
  }
  if (lw) SDL_RenderSetLogicalSize(s_renderer, lw, lh);
}

static void FreeTouchTextures(void) {
  for (int i = 0; i < kDkc1TouchImageCount; i++)
    if (s_touch_textures[i]) {
      SDL_DestroyTexture(s_touch_textures[i]);
      s_touch_textures[i] = NULL;
    }
}

/* Sharp bilinear: nearest-neighbour prescale by whole factors, then a linear
 * fit of that larger image. Pixels stay crisp; only the fractional remainder
 * is blended, so columns never alternate in width. */
static SDL_Texture *SharpPrescale(const SDL_Rect *destination) {
  if (!destination ||
      s_fullscreen_scaling != kDkc1MacFullscreenSharpBilinear ||
      !SDL_RenderTargetSupported(s_renderer))
    return NULL;
  const int ky = destination->h / kDkc1VideoHeight;
  const int kx = destination->w / s_width;
  if (ky < 2 && kx < 2)
    return NULL;
  const int width = s_width * (kx > 1 ? kx : 1);
  const int height = kDkc1VideoHeight * (ky > 1 ? ky : 1);
  if (!s_prescale_texture || s_prescale_width != width ||
      s_prescale_height != height) {
    if (s_prescale_texture)
      SDL_DestroyTexture(s_prescale_texture);
    s_prescale_texture = SDL_CreateTexture(
        s_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
        width, height);
    s_prescale_width = s_prescale_texture ? width : 0;
    s_prescale_height = s_prescale_texture ? height : 0;
    if (!s_prescale_texture)
      return NULL;
    SDL_SetTextureBlendMode(s_prescale_texture, SDL_BLENDMODE_NONE);
    (void)SDL_SetTextureScaleMode(s_prescale_texture, SDL_ScaleModeLinear);
  }
  (void)SDL_SetTextureScaleMode(s_texture, SDL_ScaleModeNearest);
  if (SDL_SetRenderTarget(s_renderer, s_prescale_texture) != 0)
    return NULL;
  SDL_RenderCopy(s_renderer, s_texture, NULL, NULL);
  SDL_SetRenderTarget(s_renderer, NULL);
  return s_prescale_texture;
}

/* A window with a fixed aspect grows by the strip a mod keeps under the
 * picture (and shrinks again), so the picture itself keeps its size. */
static void FitWindowToFooter(void) {
  static int applied;
  const uint32_t *footer; int footer_width;
  const int rows = s_gl_presenter ? Dkc1ModsFooter(&footer, &footer_width) : 0;
  if (rows == applied || s_fullscreen || s_aspect_auto) return;
  const int before = applied;
  applied = rows;
  if (SDL_GetWindowFlags(s_window) &
      (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN_DESKTOP))
    return;
  int w, h;
  SDL_GetWindowSize(s_window, &w, &h);
  SDL_Rect usable;
  const int wanted = (h * (kDkc1VideoHeight + rows) +
                      (kDkc1VideoHeight + before) / 2) / (kDkc1VideoHeight + before);
  if (rows > before &&
      SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(s_window), &usable) == 0 &&
      wanted > usable.h - 60) {
    applied = before;  /* no room on this screen: the picture is fitted instead */
    return;
  }
  SDL_SetWindowSize(s_window, w, wanted);
}

static void PreparePresentation(void) {
  const uint8_t *display=Dkc1DesktopColorFilterApply(&s_color_filter,s_pixels,
      s_display_pixels,(size_t)s_width*kDkc1VideoHeight);
  if (!display) display=s_pixels;
#ifdef DKC1_GL_PRESENTER
  /* The flat OpenGL display draws overlay icons at window resolution; any
   * other path keeps them in the frame (applies from the next overlay). */
  Dkc1ModsSetHiresSprites(s_gl_presenter && s_graphics.display == kDkc1DisplayFlat);
  Dkc1ModsSetFooterSupported(s_gl_presenter);
  Dkc1ModsSetSidesSupported(s_gl_presenter);
  FitWindowToFooter();
  if (s_gl_presenter) {
    const Dkc1OverlaySprite *overlay = NULL;
    const int count = Dkc1ModsOverlaySprites(&overlay);
    Dkc1GlSprite sprites[32];
    int n = 0;
    for (int i = 0; i < count && n < 32; i++) {
      sprites[n].px = overlay[i].px;
      sprites[n].w = overlay[i].w;
      sprites[n].h = overlay[i].h;
      sprites[n].x = overlay[i].x;
      sprites[n].y = overlay[i].y;
      sprites[n].size = overlay[i].size;
      sprites[n].clip_y0 = overlay[i].clip_y0;
      sprites[n].clip_y1 = overlay[i].clip_y1;
      n++;
    }
    Dkc1WindowsGraphicsSetSprites(sprites, n);
    const uint32_t *side[2]; int side_height; uint32_t side_color, side_serial;
    const int side_width = Dkc1ModsSides(side, &side_height, &side_color, &side_serial);
    Dkc1WindowsGraphicsSetSides(side[0], side[1], side_width, side_height, side_color,
                                side_serial);
    /* A mod's strip goes under the picture; both are fitted as one image. */
    static uint32_t tall[kDkc1VideoMaxWidth * (kDkc1VideoHeight + 48)];
    const uint32_t *footer; int footer_width, height = kDkc1VideoHeight;
    const int rows = Dkc1ModsFooter(&footer, &footer_width);
    if (rows > 0 && rows <= 48 && footer_width == s_width) {
      const size_t picture = (size_t)s_width * kDkc1VideoHeight;
      memcpy(tall, display, picture * 4);
      memcpy(tall + picture, footer, (size_t)s_width * rows * 4);
      display = (const uint8_t *)tall;
      height += rows;
    }
    {
      Dkc1TouchQuad touch[kDkc1TouchMaxQuads];
      int tw = 0, th = 0, tn = 0;
      if (TouchOutputSize(&tw, &th)) {
        TouchLayout(tw, th);
        tn = Dkc1TouchQuads(touch, kDkc1TouchMaxQuads);
      }
      Dkc1WindowsGraphicsSetTouch(touch, tn, tw, th);
    }
    Dkc1WindowsGraphicsDraw((const uint32_t *)display,s_width,height,
                           PresentationWidth(),&s_graphics);
    return;
  }
#else
  Dkc1ModsSetHiresSprites(false);
#endif
  if (s_metal_presenter_active) {
    Dkc1MacPresentationFrameInfo info = {
      .host_frame = s_host_frame,
      .camera_x = ReadWram16(0x088b),
      .camera_y = ReadWram16(0x0895),
    };
    for (int layer = 0; layer < 4; layer++) {
      info.bg_hscroll[layer] = g_ppu->hScroll[layer];
      info.bg_vscroll[layer] = g_ppu->vScroll[layer];
    }
    Dkc1MacMetalPresenterQueueFrame(
        (const uint32_t *)display, s_width, kDkc1VideoHeight,
        PresentationWidth(), &info);
    return;
  }
  SDL_Rect destination;
  SDL_Rect *destination_ptr = NULL;
  if (s_fullscreen || s_aspect_auto) {
    int output_width = 0;
    int output_height = 0;
    if (SDL_GetRendererOutputSize(s_renderer, &output_width,
                                  &output_height) == 0 &&
        output_width > 0 && output_height > 0) {
      if (output_width != s_presentation_output_width ||
          output_height != s_presentation_output_height)
        ApplyPresentationGeometry();
      const int presentation_width = PresentationWidth();
      /* Auto width already matches the output: fill its height and let the
       * at-most-one-column rounding overflow be cropped at the sides. */
      const bool fill_height =
#ifdef DKC1_MOBILE
          false && /* a fixed 19.5:9 width is fitted, never cropped */
#endif
          s_aspect_auto &&
          AutoNeededWidth(output_width, output_height) >=
              kDkc1VideoNativeWidth;
      if (fill_height) {
        destination.h = output_height;
        destination.w = (output_height * presentation_width +
                         kDkc1VideoHeight / 2) / kDkc1VideoHeight;
      } else if ((int64_t)output_width * kDkc1VideoHeight <=
                 (int64_t)output_height * presentation_width) {
        destination.w = output_width;
        destination.h = (output_width * kDkc1VideoHeight +
                         presentation_width / 2) / presentation_width;
      } else {
        destination.h = output_height;
        destination.w = (output_height * presentation_width +
                         kDkc1VideoHeight / 2) / kDkc1VideoHeight;
      }
      destination.x = (output_width - destination.w) / 2;
      destination.y = (output_height - destination.h) / 2;
      destination_ptr = &destination;
    }
  }
  SDL_UpdateTexture(s_texture, NULL, display, s_width * 4);
  SDL_Texture *source = SharpPrescale(destination_ptr);
  if (!source) {
    source = s_texture;
    ApplyPresentationGeometryScaleMode();
  }
  SDL_RenderClear(s_renderer);
  SDL_RenderCopy(s_renderer, source, NULL, destination_ptr);
  DrawTouchRenderer();
  CaptureRendererOutput();
}

static void SubmitPresentation(void) {
#ifdef DKC1_GL_PRESENTER
  if (s_gl_presenter) {
    Dkc1WindowsGraphicsSwap();
    return;
  }
#endif
  if (!s_metal_presenter_active)
    SDL_RenderPresent(s_renderer);
}

static void Present(void) {
  PreparePresentation();
  SubmitPresentation();
}

static void OpenFirstController(void) {
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    if (!SDL_IsGameController(i)) continue;
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i);
    int known = 0;
    for (int p = 0; p < 2; p++)
      if (s_controllers[p] && SDL_JoystickInstanceID(
          SDL_GameControllerGetJoystick(s_controllers[p])) == id) known = 1;
    if (known) continue;
    for (int p = 0; p < 2; p++) if (!s_controllers[p]) {
      s_controllers[p] = SDL_GameControllerOpen(i);
      break;
    }
  }
}

static int SDLCALL HapticWorkerMain(void *unused) {
  (void)unused;
  Dkc1HapticWorker *worker = &s_haptic_worker;
  SDL_LockMutex(worker->mutex);
  while (!worker->shutdown) {
    while (!worker->shutdown && worker->request == kHapticRequestNone)
      SDL_CondWait(worker->condition, worker->mutex);
    if (worker->shutdown)
      break;
    const int request = worker->request;
    SDL_GameController *controller = s_controller;
    worker->request = kHapticRequestNone;
    worker->busy = 1;
    SDL_UnlockMutex(worker->mutex);
    if (controller) {
      if (request == kHapticRequestPulse)
        (void)SDL_GameControllerRumble(controller, 0x2800, 0x5000, 55);
      else
        (void)SDL_GameControllerRumble(controller, 0, 0, 0);
    }
    SDL_LockMutex(worker->mutex);
    worker->busy = 0;
    SDL_CondBroadcast(worker->condition);
  }
  worker->busy = 0;
  SDL_CondBroadcast(worker->condition);
  SDL_UnlockMutex(worker->mutex);
  return 0;
}

static bool HapticWorkerStart(void) {
  if (!s_haptics_enabled || s_haptic_worker.thread)
    return true;
  Dkc1HapticWorker *worker = &s_haptic_worker;
  worker->mutex = SDL_CreateMutex();
  worker->condition = SDL_CreateCond();
  if (!worker->mutex || !worker->condition)
    goto fail;
  worker->thread = SDL_CreateThread(HapticWorkerMain, "DKC1 haptics", NULL);
  if (!worker->thread)
    goto fail;
  return true;

fail:
  if (worker->condition)
    SDL_DestroyCond(worker->condition);
  if (worker->mutex)
    SDL_DestroyMutex(worker->mutex);
  *worker = (Dkc1HapticWorker){0};
  return false;
}

static void HapticWorkerRequest(int request) {
  Dkc1HapticWorker *worker = &s_haptic_worker;
  if (!worker->thread || !worker->mutex)
    return;
  SDL_LockMutex(worker->mutex);
  worker->request = request;
  SDL_CondSignal(worker->condition);
  SDL_UnlockMutex(worker->mutex);
}

static void HapticWorkerDetachController(void) {
  Dkc1HapticWorker *worker = &s_haptic_worker;
  if (!worker->mutex)
    return;
  SDL_LockMutex(worker->mutex);
  worker->request = kHapticRequestNone;
  while (worker->busy)
    SDL_CondWait(worker->condition, worker->mutex);
  SDL_UnlockMutex(worker->mutex);
}

static void HapticWorkerStop(void) {
  Dkc1HapticWorker *worker = &s_haptic_worker;
  if (!worker->thread)
    return;
  SDL_LockMutex(worker->mutex);
  worker->request = kHapticRequestNone;
  while (worker->busy)
    SDL_CondWait(worker->condition, worker->mutex);
  worker->shutdown = 1;
  SDL_CondSignal(worker->condition);
  SDL_UnlockMutex(worker->mutex);
  SDL_WaitThread(worker->thread, NULL);
  SDL_DestroyCond(worker->condition);
  SDL_DestroyMutex(worker->mutex);
  *worker = (Dkc1HapticWorker){0};
}

static void StopControllerRumble(void) {
  if (s_haptic_worker.thread)
    HapticWorkerRequest(kHapticRequestStop);
  else if (s_controller)
    (void)SDL_GameControllerRumble(s_controller, 0, 0, 0);
}

static void PulseStompHaptic(void) {
  if (!s_haptics_enabled || !s_controller)
    return;
  /* A short, brighter high-frequency pulse reads as a stomp without masking
   * controller input or blocking the frame-critical thread on Bluetooth I/O. */
  HapticWorkerRequest(kHapticRequestPulse);
}

#ifdef _WIN32
/* ROM-free output test using SDL's virtual device callback, not physical motors. */
static SDL_atomic_t s_test_rumble_pulses, s_test_rumble_stops;
static int SDLCALL TestRumbleCallback(void *unused, Uint16 low, Uint16 high) {
  (void)unused;
  if (low == 0x2800 && high == 0x5000) SDL_AtomicAdd(&s_test_rumble_pulses,1);
  if (!low && !high) SDL_AtomicAdd(&s_test_rumble_stops,1);
  return 0;
}
static int HapticOutputTest(void) {
  SDL_VirtualJoystickDesc desc = {0};
  desc.version=SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
  desc.type=SDL_JOYSTICK_TYPE_GAMECONTROLLER;
  desc.naxes=SDL_CONTROLLER_AXIS_MAX;desc.nbuttons=SDL_CONTROLLER_BUTTON_MAX;
  desc.name="DKC1 rumble output test";desc.Rumble=TestRumbleCallback;
  int device=SDL_JoystickAttachVirtualEx(&desc), result=1;
  if (device<0) return 1;
  s_controller=SDL_GameControllerOpen(device);
  if (!s_controller || !SDL_GameControllerHasRumble(s_controller)) goto done;
  s_haptics_enabled=1;
  if (!HapticWorkerStart() || !HapticWorkerStart()) goto done;
  PulseStompHaptic();
  for(int i=0;i<100 && !SDL_AtomicGet(&s_test_rumble_pulses);i++)SDL_Delay(5);
  if(SDL_AtomicGet(&s_test_rumble_pulses)!=1)goto done;
  s_haptics_enabled=0;StopControllerRumble();PulseStompHaptic();
  for(int i=0;i<100 && !SDL_AtomicGet(&s_test_rumble_stops);i++)SDL_Delay(5);
  SDL_Delay(20);
  if(SDL_AtomicGet(&s_test_rumble_pulses)!=1 || !SDL_AtomicGet(&s_test_rumble_stops))goto done;
  result=0;
done:
  HapticWorkerStop();
  if(s_controller)SDL_GameControllerClose(s_controller);
  s_controller=NULL;SDL_JoystickDetachVirtual(device);
  if(!result)puts("HAPTICS_OUTPUT_PASS: real worker pulse, disable and stop reach the SDL virtual-controller driver");
  else fprintf(stderr,"Haptics output test failed: %s\n",SDL_GetError());
  return result;
}
#endif

static void ControllerRemoved(SDL_JoystickID instance) {
  for (int p = 0; p < 2; p++) {
    SDL_GameController *pad = s_controllers[p];
    if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != instance)
      continue;
    if (p == 0) HapticWorkerDetachController();
    (void)SDL_GameControllerRumble(pad, 0, 0, 0);
    SDL_GameControllerClose(pad);
    s_controllers[p] = NULL;
  }
}

static bool KeyPressed(int scancode, void *context) {
  const uint8_t *keys = context;
  return scancode > 0 && scancode < SDL_NUM_SCANCODES && keys[scancode];
}

static bool GameKeyPressed(int scancode, void *context) {
  if (s_controls.assist_enabled)
    for (int i = 0; i < 4; i++)
      if (scancode == s_controls.assist_keys[i]) return false;
  return KeyPressed(scancode, context);
}

static int16_t UpPositiveAxis(SDL_GameController *pad, SDL_GameControllerAxis axis) {
  int value = -(int)SDL_GameControllerGetAxis(pad, axis);
  return (int16_t)(value > 32767 ? 32767 : value);
}

static void CycleDisplayFilter(void);
static void OpenOverlayMenu(void);

/* True when a player or assist binding uses this controller button, so a
 * built-in shortcut on it must stay out of the way. */
static bool PadButtonBound(int standard_button) {
  const int value = DKC1_PAD_BUTTON(standard_button);
  for (int p = 0; p < 2; p++)
    for (int i = 0; i < DKC1_MAX_BINDINGS; i++)
      if (s_controls.pads[p][i] == value) return true;
  for (int i = 0; i < DKC1_MAX_ASSIST_BINDINGS; i++)
    if (s_controls.assist_pads[i] == value) return true;
  return false;
}

static uint32_t PollInput(void) {
  s_host_actions = 0;
  Dkc1ModsSetTriggers(false, false);
  if (!(SDL_GetWindowFlags(s_window) & SDL_WINDOW_INPUT_FOCUS) ||
      (SDL_GetModState() & KMOD_GUI)) return 0;
  const uint8_t *keys = SDL_GetKeyboardState(NULL);
  {
    int count = 0;
    const uint8_t *all = SDL_GetKeyboardState(&count);
    Dkc1ModsSetKeyboard(all, count);
  }
  /* Typing in the mod console must not move the Kong. */
  static const uint8_t kNoKeys[SDL_NUM_SCANCODES];
  if (Dkc1ModConsoleIsOpen()) keys = kNoKeys;
  if (Dkc1TouchTakeMenu() && !s_input_release_gate) {
    OpenOverlayMenu();
    return 0;
  }
  Dkc1GamepadState pads[2] = {0};
  const uint32_t button_masks[] = {
    kDkc1GamepadA, kDkc1GamepadB, kDkc1GamepadX, kDkc1GamepadY,
    kDkc1GamepadBack, kDkc1GamepadGuide, kDkc1GamepadStart,
    kDkc1GamepadLeftStick, kDkc1GamepadRightStick,
    kDkc1GamepadLeftShoulder, kDkc1GamepadRightShoulder,
    kDkc1GamepadDpadUp, kDkc1GamepadDpadDown,
    kDkc1GamepadDpadLeft, kDkc1GamepadDpadRight
  };
  size_t count = 0;
  for (int i = 0; i < 2; i++) if (s_controllers[i]) {
    SDL_GameController *pad = s_controllers[i];
    Dkc1GamepadState *state = &pads[count++];
    for (int b = 0; b < 15; b++)
      if (SDL_GameControllerGetButton(pad, (SDL_GameControllerButton)b))
        state->buttons |= button_masks[b];
    state->left_x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
    state->left_y = UpPositiveAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
    state->right_x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
    state->right_y = UpPositiveAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
    state->left_trigger = (uint8_t)(SDL_GameControllerGetAxis(pad,
                                  SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 129);
    state->right_trigger = (uint8_t)(SDL_GameControllerGetAxis(pad,
                                   SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 129);
  }
  {
    enum { kTriggerHeld = 60 }; /* of 254 */
    bool left = false, right = false;
    for (size_t i = 0; i < count; i++) {
      left |= pads[i].left_trigger > kTriggerHeld;
      right |= pads[i].right_trigger > kTriggerHeld;
    }
    Dkc1ModsSetTriggers(left, right);
  }
  unsigned menu_buttons=0;
  for (size_t i=0;i<count;i++) menu_buttons|=pads[i].buttons;
  if ((menu_buttons&kDkc1GamepadGuide) ||
      (menu_buttons&(kDkc1GamepadStart|kDkc1GamepadBack))==(kDkc1GamepadStart|kDkc1GamepadBack)) {
    if (!s_input_release_gate) OpenPauseMenu(0);
    return 0;
  }
  /* Controller shortcuts on every desktop: L3 (left stick click) cycles the
   * display filter and R3 opens the mods menu, unless that click is bound
   * to a game or assist button. They act once per press. */
  {
    enum { kLeftStickButton = 7, kRightStickButton = 8 }; /* SDL standard */
    static unsigned previous;
    const unsigned held = menu_buttons & (kDkc1GamepadLeftStick | kDkc1GamepadRightStick);
    const unsigned pressed = held & ~previous;
    previous = held;
    if (!s_input_release_gate) {
      if ((pressed & kDkc1GamepadLeftStick) && !PadButtonBound(kLeftStickButton))
        CycleDisplayFilter();
      if ((pressed & kDkc1GamepadRightStick) && !PadButtonBound(kRightStickButton)) {
        OpenOverlayMenu();
        return 0;
      }
    }
  }
  s_host_actions = Dkc1ApplyAssistGate(Dkc1MapAssistBindings(
      s_controls.assist_keys, s_controls.assist_pads, KeyPressed, (void *)keys,
      pads, count, 30), 0, s_controls.assist_enabled != 0);
  uint32_t keyboard[2];
  int bindings[2][12];
  memcpy(bindings, s_controls.pads, sizeof bindings);
  for (int p = 0; p < 2; p++) {
    keyboard[p] = Dkc1MapKeyboardBindings(s_controls.keys[p],
                                          GameKeyPressed, (void *)keys);
    if (s_controls.assist_enabled)
      for (int i = 0; i < 12; i++) for (int a = 0; a < 4; a++)
        if (bindings[p][i] == s_controls.assist_pads[a]) bindings[p][i] = 0;
  }
  uint32_t result=Dkc1RoutePlayerInputsWithBindings(keyboard,pads,count,
      s_controls.source,s_controls.deadzone,bindings);
  /* Touch: a controller or game key hides Auto controls; MENU opens the
   * overlay menu; the touch buttons belong to player 1. */
  if (result || menu_buttons) Dkc1TouchOtherInput();
  result |= Dkc1TouchButtons() & 0xFFF;
  if (s_input_release_gate) {
    if (!result && !s_host_actions) s_input_release_gate=0;
    s_host_actions=0; return 0;
  }
  return result;
}

/* The default output's own rate, so SDL passes our samples through untouched.
 * DKC1_AUDIO_DEVICE_RATE overrides it (32040 reproduces the old path where
 * SDL did the conversion). */
static int PreferredAudioDeviceRate(void) {
  const char *forced = getenv("DKC1_AUDIO_DEVICE_RATE");
  if (forced && *forced) {
    const int rate = atoi(forced);
    if (rate >= 8000 && rate <= 192000) return rate;
  }
  int rate = 48000;
#if SDL_VERSION_ATLEAST(2, 24, 0)
  SDL_AudioSpec spec;
  char *name = NULL;
  if (SDL_GetDefaultAudioInfo(&name, &spec, 0) == 0 && spec.freq >= 22050 &&
      spec.freq <= 192000)
    rate = spec.freq;
  SDL_free(name);
#endif
  return rate;
}

/* One emulated frame of natives, expressed in device frames. */
static double AudioDeviceFramesPerBlock(void) {
  return kAudioFramesPerBlock * (double)s_audio_device_rate / kAudioRate;
}

static bool InitAudio(void) {
  SDL_AudioSpec desired, obtained;
  const char *preroll = getenv("DKC1_AUDIO_PREROLL");
  if (preroll && *preroll) {
    const int parsed = atoi(preroll);
    if (parsed >= 1 && parsed <= 4)
      s_audio_preroll_blocks = (unsigned)parsed;
  }
  SDL_zero(desired);
  desired.freq = PreferredAudioDeviceRate();
  desired.format = AUDIO_S16SYS;
  desired.channels = kAudioChannels;
  desired.samples = kAudioScratchFrames;
  desired.callback = NULL;
  s_audio_device = SDL_OpenAudioDevice(NULL, 0, &desired, &obtained, 0);
  if (!s_audio_device) {
    fprintf(stderr, "warning: audio unavailable: %s\n", SDL_GetError());
    return false;
  }
  s_audio_device_rate = obtained.freq;
  s_audio_target_frames = obtained.samples / 2.0 +
      s_audio_preroll_blocks * AudioDeviceFramesPerBlock();
  RtlSetAudioOutputRate(s_audio_device_rate);
  /* Do not start CoreAudio on an empty engine ring. The native producer needs
   * a few cartridge frames to reach its normal occupancy, after which the SDL
   * device receives a short host-side preroll. */
  SDL_PauseAudioDevice(s_audio_device, 1);
  AudioTraceStats stats;
  audio_trace_get_stats(&stats);
  s_audio_ring_frames = stats.occupancy_current;
  s_audio_internal_underflows = stats.output_underflows;
  s_audio_ring_start_threshold = stats.occupancy_current
      ? kAudioFramesPerBlock + 2 : kAudioRingStartFrames;
  s_audio_waiting_for_ring =
      stats.occupancy_current < s_audio_ring_start_threshold;
  s_audio_started = 0;
  return true;
}

/* Gain of the start menu's scene audio (Dkc1TitleSceneAudioGain); 1 for
 * the game. */
static float s_scene_gain = 1.0f, s_scene_gain_applied = 1.0f;
static bool s_scene_audio_live;

static void ResetAudioTimeline(void) {
  s_audio_fill_average = -1.0;
  s_audio_ratio = 1.0;
  if (!s_audio_device)
    return;
  /* SDL's queue belongs to the abandoned host timeline after a rewind or
   * pause. The runtime load already rebases the APU-port guest timeline; this
   * clears the other half and resumes only after a fresh device preroll. */
  SDL_ClearQueuedAudio(s_audio_device);
  SDL_PauseAudioDevice(s_audio_device, 1);
  s_audio_accumulator = 0.0;
  s_audio_started = 0;
  s_audio_last_queued_frames = 0;
  AudioTraceStats stats;
  audio_trace_get_stats(&stats);
  s_audio_ring_frames = stats.occupancy_current;
  s_audio_internal_underflows = stats.output_underflows;
  s_audio_ring_start_threshold = kAudioFramesPerBlock + 2;
  s_audio_waiting_for_ring =
      stats.occupancy_current < s_audio_ring_start_threshold;
}

static void PumpAudio(void) {
  if (!s_audio_device)
    return;
  if (s_audio_recovery_requested) {
    /* SDL may report an empty software queue while CoreAudio still owns
     * buffered samples, so zero queue occupancy alone is not starvation.
     * A long display-callback gap or fixed-clock deadline miss is the reliable
     * host-stall signal. */
    s_audio_recovery_requested = 0;
    s_audio_starvations++;
    ResetAudioTimeline();
  }
  AudioTraceStats stats;
  if (s_audio_waiting_for_ring || s_audio_collect_stats) {
    audio_trace_get_stats(&stats);
    s_audio_ring_frames = stats.occupancy_current;
    s_audio_internal_underflows = stats.output_underflows;
    if (s_audio_waiting_for_ring) {
      if (stats.occupancy_current < s_audio_ring_start_threshold)
        return;
      s_audio_waiting_for_ring = 0;
    }
  }

  const Uint32 bytes_per_frame =
      kAudioChannels * (Uint32)sizeof(int16_t);
  Uint32 queued_frames =
      SDL_GetQueuedAudioSize(s_audio_device) / bytes_per_frame;
  s_audio_last_queued_frames = queued_frames;
  /* Keep the queued device fed at the selected host presentation cadence.
   * The release clock is exactly 60 Hz; the opted-in display-link path updates
   * this rate only from stable 50-75 Hz callback intervals. */
  /* Hold the device queue near its target. The correction is not a second
   * resampling pass over finished audio: it only changes how many device
   * frames this host frame asks the engine for, and the engine's single
   * band-limited conversion absorbs it. Its own servo then keeps the native
   * ring balanced, so both buffers stay put with one interpolation stage. */
  const int audible = !s_fast_forward && !s_paused;
  if (audible) {
    s_audio_fill_average = Dkc1AudioFillAverage(
        s_audio_fill_average, queued_frames, 0.02);
    s_audio_ratio = s_audio_started ? Dkc1AudioRateRatio(
        s_audio_fill_average, s_audio_target_frames, 0.005, 4.0) : 1.0;
  }
  s_audio_accumulator +=
      (double)s_audio_device_rate / s_audio_pacing_fps *
      (audible ? s_audio_ratio : 1.0);
  int frames = (int)s_audio_accumulator;
  s_audio_accumulator -= frames;
  if (frames <= 0)
    return;
  if (frames > kAudioScratchFrames)
    frames = kAudioScratchFrames;
  RtlRenderAudio(s_audio_scratch, frames, kAudioChannels);
  Dkc1Msu1Mix(s_msu1, s_audio_scratch, frames, kAudioChannels,
              s_audio_device_rate);
  if (!s_paused && !Dkc1ModMenuIsOpen())
    Dkc1ModsMixAudio(s_audio_scratch, frames, kAudioChannels,
                     s_audio_device_rate);
  /* Always consume the canonical audio, including muted assist frames. */
  if (!audible) return;
  if (queued_frames >= (Uint32)(s_audio_device_rate / 4)) {
    s_audio_drops++;
    ResetAudioTimeline();
    return;
  }
  const Uint32 bytes = (Uint32)frames * kAudioChannels * sizeof(int16_t);
  int volume=s_graphics.audio_enabled ? s_graphics.volume : 0;
  /* The start menu's scene fades its music out before it changes level;
   * the gain moves linearly across the block, never in a step. */
  const float gain_from = s_scene_gain_applied, gain_to = s_scene_gain;
  s_scene_gain_applied = gain_to;
  if (volume!=100 || gain_from!=1.0f || gain_to!=1.0f)
    for (int f=0;f<frames;f++) {
      const float g = (gain_from + (gain_to - gain_from) * (float)f / (float)frames) *
                      (float)volume / 100.0f;
      for (int c=0;c<kAudioChannels;c++) {
        const int i = f * kAudioChannels + c;
        s_audio_scratch[i]=(int16_t)((float)s_audio_scratch[i]*g);
      }
    }
  if (SDL_QueueAudio(s_audio_device, s_audio_scratch, bytes) != 0) {
    s_audio_drops++;
    return;
  }
  queued_frames += (Uint32)frames;
  s_audio_last_queued_frames = queued_frames;
  if (s_audio_collect_stats) {
    audio_trace_get_stats(&stats);
    s_audio_ring_frames = stats.occupancy_current;
    s_audio_internal_underflows = stats.output_underflows;
  }
  if (!s_audio_started &&
      queued_frames >= s_audio_preroll_blocks * AudioDeviceFramesPerBlock()) {
    SDL_PauseAudioDevice(s_audio_device, 0);
    s_audio_started = 1;
  }
}

static void ClearRewind(void) {
  Dkc1RewindHistoryDestroy(&s_rewind);
  free(s_rewind_scratch);
  s_rewind_scratch = NULL;
  s_rewind_state_capacity = 0;
}

static void CaptureRewind(void) {
  if (!s_controls.assist_enabled || s_host_frame % 3) return;
  size_t size = RtlSaveSnapshotToMemory(NULL, 0);
  if (!size) return;
  if (size > s_rewind_state_capacity) {
    ClearRewind();
    /* Sparse shadow snapshots vary as the camera moves. Store their actual
     * length inside a fixed-capacity slot, growing only at capacity bands;
     * equality of successive serialized sizes is not a rewind invariant. */
    size_t state_capacity = 512u * 1024u;
    while (state_capacity < size && state_capacity < 128u * 1024u * 1024u)
      state_capacity *= 2;
    if (state_capacity < size) return;
    size_t record = sizeof(size_t) + state_capacity + sizeof s_pixels;
    size_t capacity = (128u * 1024u * 1024u) / record;
    if (capacity > 300) capacity = 300;
    if (!capacity || !Dkc1RewindHistoryInit(&s_rewind, record, capacity)) return;
    s_rewind_scratch = calloc(1, record);
    if (!s_rewind_scratch) { ClearRewind(); return; }
    s_rewind_state_capacity = state_capacity;
    fprintf(stderr, "[rewind] state=%zu record=%zu capacity=%zu seconds=%.2f\n",
            size, record, capacity, capacity / 20.0);
  }
  memcpy(s_rewind_scratch, &size, sizeof size);
  if (RtlSaveSnapshotToMemory(s_rewind_scratch + sizeof size,
                               s_rewind_state_capacity) != size) {
    ClearRewind();
    return;
  }
  memcpy(s_rewind_scratch + sizeof size + s_rewind_state_capacity,
         s_pixels, sizeof s_pixels);
  Dkc1RewindHistoryPush(&s_rewind, s_rewind_scratch);
}

static void ReconcileHostTimeline(void) {
  ResetAudioTimeline();
  Dkc1MacMetalPresenterFlush();
  Dkc1Msu1Reset(s_msu1);
  ObserveMsu1MusicState();
  s_stomp_probe = (Dkc1StompProbe){0};
  StopControllerRumble();
  Dkc1InputPlaybackFree(&s_input_playback);
  s_reanchor_pacer = 1;
}

static void ReanchorRecorder(void) {
  char error[256];
  if (!Dkc1FlightRecorderReanchorAfterStateLoad(s_host_frame, error, sizeof error))
    fprintf(stderr, "recorder reanchor failed: %s\n", error);
}

static void RewindOneStep(void) {
  if (Dkc1RewindHistoryPop(&s_rewind, s_rewind_scratch)) {
    size_t size;
    memcpy(&size, s_rewind_scratch, sizeof size);
    if (size > s_rewind_state_capacity ||
        !RtlLoadSnapshotFromMemory(s_rewind_scratch + sizeof size, size)) {
      ClearRewind();
      s_paused = 1;
      snprintf(s_status, sizeof s_status, "rewind load failed; paused");
      return;
    }
    memcpy(s_pixels, s_rewind_scratch + sizeof size + s_rewind_state_capacity,
           sizeof s_pixels);
    ReconcileHostTimeline();
    s_rewind_pops++;
  }
}

static const char *StateSlotPath(void) {
  static const char *paths[]={"quicksave.state","slot2.state","slot3.state","slot4.state","slot5.state"};
  return paths[s_graphics.state_slot];
}
static void ModStatePath(char *out, size_t size) {
  snprintf(out, size, "%s.mods", StateSlotPath());
}

static void QuickSave(void) {
  if (RtlSaveSnapshot(StateSlotPath())) {
    char mods[PATH_MAX];
    ModStatePath(mods, sizeof mods);
    if (!Dkc1ModsSaveState(mods)) remove(mods);
    snprintf(s_status, sizeof s_status, "saved %s",StateSlotPath());
  }
  else
    snprintf(s_status, sizeof s_status, "quick save FAILED");
  s_reanchor_pacer = 1;
  UpdateTitle();
}

static void QuickLoad(void) {
  if (!RtlLoadSnapshot(StateSlotPath())) {
    snprintf(s_status, sizeof s_status, "quick load FAILED");
  } else {
    ClearRewind();
    ReconcileHostTimeline();
    char error[256];
    if (!Dkc1FlightRecorderReanchorAfterStateLoad(
            s_host_frame, error, sizeof error))
      snprintf(s_status, sizeof s_status,
               "loaded; recorder reanchor failed: %.160s", error);
    else
      snprintf(s_status, sizeof s_status, "loaded %s",StateSlotPath());
    {
      char mods[PATH_MAX];
      ModStatePath(mods, sizeof mods);
      Dkc1ModsLoadState(mods);
    }
    Dkc1AchievementsStateLoaded();
    Dkc1DrawPpuFrame();
    Present();
  }
  s_reanchor_pacer = 1;
  UpdateTitle();
}

static void OverlayMenuClosed(void);
static void SyncTextInput(void);

/* The machine as it was before the first frame, for Reset Game. */
static uint8_t *s_power_on;
static size_t s_power_on_size;

static void SavePowerOnState(void) {
  const size_t size = RtlSaveSnapshotToMemory(NULL, 0);
  s_power_on = size ? malloc(size) : NULL;
  if (s_power_on && RtlSaveSnapshotToMemory(s_power_on, size) == size) {
    s_power_on_size = size;
  } else {
    free(s_power_on);
    s_power_on = NULL;
  }
}

static bool ConfirmReset(void) {
  const SDL_MessageBoxButtonData buttons[] = {
      {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Reset"}};
  const SDL_MessageBoxData box = {
      SDL_MESSAGEBOX_WARNING, s_window, "Reset Game",
      "Restart the game from the beginning?\n"
      "Progress since your last in-game save will be lost.",
      2, buttons, NULL};
  int button = 0;
  return SDL_ShowMessageBox(&box, &button) == 0 && button == 1;
}

/* Like the console's reset button: the game starts again from power-on and
 * the in-game saves stay. Quick saves, settings, mods and an online session
 * are left alone. */
static void ResetGameNow(void);
static void ResetGame(void) {
  if (Dkc1ModMenuIsLauncher() || !s_power_on) return; /* not started yet */
  StopControllerRumble();
  if (s_audio_device) SDL_PauseAudioDevice(s_audio_device, 1);
  const bool confirmed = ConfirmReset();
  s_input_release_gate = 1;
  s_host_actions = s_previous_host_actions = 0;
  if (!confirmed) {
    if (!s_paused && !Dkc1ModMenuIsOpen()) ResetAudioTimeline();
    s_reanchor_pacer = 1;
    return;
  }
  ResetGameNow();
}

/* The in-game menu's Reset Game (it has asked already): runs at the top of
 * the next loop pass, outside the menu's own input handling. */
static int s_reset_requested;
static void ResetFromMenu(void) { s_reset_requested = 1; }

static void ResetGameNow(void) {
  if (Dkc1ModMenuIsLauncher() || !s_power_on) return;
  StopControllerRumble();
  s_input_release_gate = 1;
  s_host_actions = s_previous_host_actions = 0;
  if (Dkc1ModMenuIsOpen()) {
    Dkc1ModMenuClose();
    OverlayMenuClosed();
  }
  uint8_t saves[kDkc1SramSize];
  const size_t save_size = (size_t)g_sram_size < sizeof saves ? (size_t)g_sram_size : sizeof saves;
  memcpy(saves, g_sram, save_size);
  if (!RtlLoadSnapshotFromMemory(s_power_on, s_power_on_size)) {
    snprintf(s_status, sizeof s_status, "reset FAILED");
    s_reanchor_pacer = 1;
    return;
  }
  /* As the start menu's scene does when it hands over: a snapshot does not
   * carry the audio pacing and SPC player state (1: keep the saves). */
  RtlReset(1);
  memcpy(g_sram, saves, save_size);
  ClearRewind();
  s_rewinding = 0;
  s_paused = s_step_once = 0;
  ReconcileHostTimeline();
  ReanchorRecorder();
  Dkc1ModsOnStateLoaded();
  Dkc1AchievementsStateLoaded();
  Dkc1BeginDrawing(s_pixels, (size_t)s_width * 4);
  SyncTextInput();
  ResetAudioTimeline(); /* resumes after a fresh preroll */
  s_reanchor_pacer = 1;
  snprintf(s_status, sizeof s_status, "game reset");
}

static void ExportRepro(void) {
  if (s_rewinding) ReanchorRecorder();
  char bundle[PATH_MAX];
  char error[256];
  if (Dkc1FlightRecorderExport(s_host_frame, bundle, sizeof bundle,
                               error, sizeof error))
    snprintf(s_status, sizeof s_status, "repro: %.180s", bundle);
  else
    snprintf(s_status, sizeof s_status, "repro failed: %.180s", error);
  s_reanchor_pacer = 1;
  UpdateTitle();
}

/* Switch only the host presentation width. The cartridge state is left
 * untouched, while the existing visible frame is center-cropped or centered
 * over black so a paused aspect change is immediately intelligible. */
static Dkc1VideoAspect HostAspect(void) {
  return s_aspect_auto ? kDkc1VideoAspectCustom : Dkc1VideoGetAspect();
}

/* Rebind the PPU, framebuffer and texture to a new even source width. The
 * previous image is re-centred so the next present shows no stale columns. */
static bool RebindRenderWidth(int new_width) {
  const int old_width = s_width;
  if (new_width == old_width)
    return true;
  ClearRewind();
  if (!Dkc1VideoSetRenderWidth(new_width))
    return false;
  SDL_Texture *new_texture = NULL;
  if (!s_gl_presenter) {
    new_texture = SDL_CreateTexture(
        s_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        new_width, kDkc1VideoHeight);
    if (!new_texture) {
      Dkc1VideoSetRenderWidth(old_width);
      snprintf(s_status, sizeof s_status, "aspect change failed: %.180s",
               SDL_GetError());
      UpdateTitle();
      return false;
    }
    SDL_SetTextureBlendMode(new_texture, SDL_BLENDMODE_NONE);
  }

  static uint8_t remapped[kDkc1VideoMaxWidth * kDkc1VideoHeight * 4];
  const int copy_width = old_width < new_width ? old_width : new_width;
  const int source_x = old_width > new_width ? (old_width - new_width) / 2 : 0;
  const int dest_x = new_width > old_width ? (new_width - old_width) / 2 : 0;
  memset(remapped, 0, sizeof remapped);
  for (int y = 0; y < kDkc1VideoHeight; y++) {
    memcpy(remapped + ((size_t)y * new_width + dest_x) * 4,
           s_pixels + ((size_t)y * old_width + source_x) * 4,
           (size_t)copy_width * 4);
  }
  memcpy(s_pixels, remapped,
         (size_t)new_width * kDkc1VideoHeight * 4);

  if (!s_gl_presenter) {
    SDL_DestroyTexture(s_texture);
    s_texture = new_texture;
  }
  s_width = new_width;
  Dkc1BeginDrawing(s_pixels, (size_t)s_width * 4);
  ApplyPresentationGeometry();
  s_reanchor_pacer = 1;
  return true;
}

static void SetAspectMode(Dkc1VideoAspect requested) {
  const bool auto_mode = requested == kDkc1VideoAspectCustom;
  if (HostAspect() == requested)
    return;
  s_aspect_auto = auto_mode;
  int width = kDkc1VideoNativeWidth;
  if (auto_mode)
    width = AutoRenderWidth();
  else if (requested == kDkc1VideoAspect16x10)
    width = kDkc1VideoWidescreen16x10Width;
  else if (requested == kDkc1VideoAspect16x9)
    width = kDkc1VideoWidescreenWidth;
  if (!RebindRenderWidth(width)) {
    s_aspect_auto = 0;
    return;
  }
  /* A same-width switch (auto at a 16:9 window) still changes the fit. */
  ApplyPresentationGeometry();
  s_graphics.aspect = HostAspect(); Dkc1MacSaveGraphics(&s_graphics);
  /* Presets size the window to themselves; auto follows the window. */
  if (!s_fullscreen && !auto_mode)
    ApplyWindowedSize();
  snprintf(s_status, sizeof s_status, "aspect changed to %s (%dx%d)",
           AspectName(HostAspect()), s_width, kDkc1VideoHeight);
  Present();
  UpdateTitle();
}

/* Auto aspect: re-derive the source width after a resize, on the frame it
 * arrives, so the picture keeps filling the window while it is dragged. A
 * mid-level width change recalibrates the terrain on that same frame. */
static void UpdateAutoRenderWidth(void) {
  if (!s_aspect_auto)
    return;
  s_auto_width_pending = 0;
  const int width = AutoRenderWidth();
  if (width != s_width && RebindRenderWidth(width)) {
    snprintf(s_status, sizeof s_status, "auto width %dx%d", s_width,
             kDkc1VideoHeight);
    UpdateTitle();
  }
}

/* A mod's strips take the place of the wide margins: while they show, the
 * picture has the game's own 256 columns. The chosen aspect is kept and comes
 * back with the margins. A window too narrow for both grows when it can. */
static void UpdateSides(void) {
  static int missing, window_before;
  const uint32_t *side[2]; int height; uint32_t color, serial;
  const int side_width = s_gl_presenter ? Dkc1ModsSides(side, &height, &color, &serial) : 0;
  if (side_width) {
    missing = 0;
    const bool first = !s_sides_width;
    if (first || s_width != kDkc1VideoNativeWidth) {
      s_sides_width = s_width;
      if (s_width != kDkc1VideoNativeWidth) RebindRenderWidth(kDkc1VideoNativeWidth);
    }
    int w, h;
    SDL_Rect usable;
    SDL_GetWindowSize(s_window, &w, &h);
    const int wanted = h * 4 / 3 + 2 * h * side_width / height;
    if (first && !s_fullscreen && w < wanted &&
        !(SDL_GetWindowFlags(s_window) &
          (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN_DESKTOP)) &&
        SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(s_window), &usable) == 0) {
      window_before = w;
      SDL_SetWindowSize(s_window, wanted < usable.w ? wanted : usable.w, h);
    }
  } else if (s_sides_width && ++missing > 20) {
    const int width = s_sides_width;
    s_sides_width = 0;
    RebindRenderWidth(s_aspect_auto ? AutoRenderWidth() : width);
    if (window_before && !s_fullscreen) {
      int w, h;
      SDL_GetWindowSize(s_window, &w, &h);
      SDL_SetWindowSize(s_window, window_before, h);
    }
    window_before = 0;
  }
}

static void SetFullscreen(int fullscreen) {
#ifdef DKC1_MOBILE
  (void)fullscreen; /* always fullscreen */
  return;
#endif
  s_fullscreen = fullscreen != 0;
#ifdef _WIN32
  /* The native menu bar would otherwise remain drawn across the top of the
   * borderless fullscreen window and shorten the drawable. */
  if (s_fullscreen)
    Dkc1WindowsShowMenuBar(0);
#endif
  if (SDL_SetWindowFullscreen(
          s_window, s_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
    s_fullscreen = !s_fullscreen;
    snprintf(s_status, sizeof s_status, "fullscreen change failed: %.170s",
             SDL_GetError());
  }
#ifdef _WIN32
  /* Restore before ApplyWindowedSize so SDL accounts for the bar height. */
  Dkc1WindowsShowMenuBar(!s_fullscreen);
#endif
  s_graphics.fullscreen=s_fullscreen; Dkc1MacSaveGraphics(&s_graphics);
  ApplyPresentationGeometry();
  if (!s_fullscreen)
    ApplyWindowedSize();
  s_reanchor_pacer = 1;
  UpdateTitle();
}

static void SetFullscreenScaling(Dkc1MacFullscreenScaling scaling) {
  if (scaling < kDkc1MacFullscreenSmooth ||
      scaling >= kDkc1MacFullscreenScalingCount)
    scaling = kDkc1MacFullscreenSharpBilinear;
  s_fullscreen_scaling = scaling;
  s_graphics.upscaler=scaling==kDkc1MacFullscreenSmooth ? kDkc1UpscalerBilinear : scaling==kDkc1MacFullscreenPixelSharp ? kDkc1UpscalerNearest : kDkc1UpscalerSharpBilinear;
  Dkc1MacSaveGraphics(&s_graphics);
  Dkc1MacSetFullscreenScaling(s_fullscreen_scaling);
  ApplyPresentationGeometry();
  static const char *const names[] = {
    "smooth", "sharp bilinear", "pixel sharp"
  };
  snprintf(s_status, sizeof s_status, "fullscreen scaling: %s",
           names[s_fullscreen_scaling]);
  s_reanchor_pacer = 1;
  Present();
  UpdateTitle();
}

/* Level-wall presentation is host-only and takes effect on the next frame;
 * nothing in the cartridge or the shadow depends on it, so no reload. */
static void SetEdgePolicy(Dkc1EdgePolicy policy) {
  if (policy < kDkc1EdgeReflect || policy >= kDkc1EdgePolicyCount)
    policy = kDkc1EdgeGlide;
  Dkc1VideoSetEdgePolicy(policy);
  Dkc1MacSetWidescreenEdge(policy);
  s_graphics.edge=policy; Dkc1MacSaveGraphics(&s_graphics);
  snprintf(s_status, sizeof s_status, "level edge: %s",
           Dkc1EdgePolicyName(policy));
  UpdateTitle();
}

const char *Dkc1MacHostStatus(void) { return s_status; }

void Dkc1MacAssistEnabled(int enabled) {
  s_controls.assist_enabled=enabled!=0;
  Dkc1MacSaveControls(&s_controls);
  if (!enabled) ClearRewind();
  s_host_actions=s_previous_host_actions=0;
}

/* Music and effect volumes. DKC's sound driver sets ARAM $01A0+v while a
 * sound effect holds voice v (CODE_1173 sets it, CODE_0A69 clears it when
 * the effect's channel 8+v ends; reference SPC700_Engine_DKC1.asm), so the
 * DSP scales each voice by the volume of what it is playing at that
 * sample. Both at 100 leave the DSP untouched. MSU-1 music follows the
 * music volume. */
enum { kDkcSfxVoiceFlags = 0x01A0 };
static void ApplyVoiceVolumes(void) {
  const int music = s_graphics.music_volume, sfx = s_graphics.sfx_volume;
  if (g_snes && g_snes->apu && g_snes->apu->dsp) {
    if (music >= 100 && sfx >= 100)
      dsp_setVoiceClassGain(g_snes->apu->dsp, -1, 256, 256);
    else
      dsp_setVoiceClassGain(g_snes->apu->dsp, kDkcSfxVoiceFlags,
                            music * 256 / 100, sfx * 256 / 100);
  }
  Dkc1Msu1SetVolume(s_msu1, music / 100.0);
}

void Dkc1MacApplyGraphics(Dkc1GraphicsSettings *settings) {
  Dkc1GraphicsSettings next=*settings; Dkc1GraphicsClamp(&next);
#ifdef DKC1_MOBILE
  next.fullscreen=1; /* a phone has no windowed mode */
#endif
  if (!s_gl_presenter && !s_metal_presenter_active && (next.display || next.upscaler==kDkc1UpscalerReconstruct)) {
    next.display=0; next.upscaler=kDkc1UpscalerNearest;
    snprintf(s_status,sizeof s_status,"Reconstruct and CRT need the OpenGL or Metal presenter.");
  }
  /* The single-pass filters exist only in the OpenGL presenter. */
  if (!s_gl_presenter && next.display>kDkc1DisplayCrt) next.display=kDkc1DisplayFlat;
  if (next.screen!=s_graphics.screen && !Dkc1DesktopColorFilterInit(&s_color_filter,next.screen))
    next.screen=s_graphics.screen;
  int resize=next.window_scale!=s_graphics.window_scale;
  int audio_change=next.audio_enabled!=s_graphics.audio_enabled;
  s_graphics=next;
  if (HostAspect()!=next.aspect) SetAspectMode(next.aspect);
  if (Dkc1VideoGetEdgePolicy()!=next.edge) SetEdgePolicy(next.edge);
  if (s_fullscreen!=next.fullscreen) SetFullscreen(next.fullscreen);
  if (resize && !s_fullscreen) ApplyWindowedSize();
  s_graphics.aspect=HostAspect();
  s_graphics.fullscreen=s_fullscreen;
  if (audio_change) ResetAudioTimeline();
  ApplyVoiceVolumes();
  Dkc1ModsSetMessageStyle(s_graphics.messages);
  Dkc1TouchSetMode(s_graphics.touch_controls);
  Dkc1TouchSetOpacity(s_graphics.touch_opacity);
  Dkc1MacSaveGraphics(&s_graphics);
  Dkc1MacMetalPresenterSetGraphics(&s_graphics);
  if (s_texture) SDL_SetTextureScaleMode(s_texture,next.upscaler==kDkc1UpscalerNearest ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
  *settings=s_graphics;
  Present(); UpdateTitle();
}

unsigned Dkc1MacPauseMenuController(void) {
  SDL_GameControllerUpdate(); unsigned result=0;
  const unsigned masks[]={kDkc1GamepadA,kDkc1GamepadB,kDkc1GamepadX,kDkc1GamepadY,
    kDkc1GamepadBack,kDkc1GamepadGuide,kDkc1GamepadStart,kDkc1GamepadLeftStick,
    kDkc1GamepadRightStick,kDkc1GamepadLeftShoulder,kDkc1GamepadRightShoulder,
    kDkc1GamepadDpadUp,kDkc1GamepadDpadDown,kDkc1GamepadDpadLeft,kDkc1GamepadDpadRight};
  for (int p=0;p<2;p++) if (s_controllers[p])
    for (int b=0;b<15;b++) if (SDL_GameControllerGetButton(s_controllers[p],b)) result|=masks[b];
  return result;
}

/* Linux has no native pause menu: Esc, the controller Guide button and
 * Start+Back open the in-game overlay menu (mods live there). The game is
 * paused while it is open. */
static void OpenFolder(const char *path) {
  char url[1200];
  snprintf(url, sizeof url, "file://%s", path);
  if (SDL_OpenURL(url) != 0)
    snprintf(s_status, sizeof s_status, "cannot open %s", path);
}

static void OpenOverlayMenu(void) {
  if (Dkc1ModMenuIsOpen()) return;
  Dkc1ModMenuOpen();
  if (!Dkc1ModMenuIsOpen()) return; /* built without Lua mods */
  StopControllerRumble();
  if (s_audio_device) SDL_PauseAudioDevice(s_audio_device, 1);
}

static void OverlayMenuClosed(void) {
  ResetAudioTimeline();
  s_host_actions = s_previous_host_actions = 0;
  s_input_release_gate = 1;
  s_reanchor_pacer = 1;
}

/* Text input runs while the console or a menu text field takes typing. */
static void SyncTextInput(void) {
  const bool want = Dkc1ModConsoleIsOpen() || Dkc1ModMenuWantsText();
  if (want && !SDL_IsTextInputActive()) {
    SDL_StartTextInput();
  } else if (!want && SDL_IsTextInputActive()) {
    SDL_StopTextInput();
  }
}

/* ---- Options pages of the overlay menu (Dkc1HostSettings) ---------------- */

enum {
  kSetDisplay, kSetUpscaler, kSetScreen, kSetAspect, kSetScale, kSetFullscreen,
  kSetApi, kSetAudio, kSetVolume, kSetMusic, kSetSfx,
  kSetKey0, kSetPad0 = kSetKey0 + 12, kSetResetControls = kSetPad0 + 12,
  kSetTouch, kSetTouchOpacity,
  kSetPartner, kSetMessages, kSetLauncher, kSetSlot, kSetWall,
  kSetCount
};
static const char *const kBindingNames[12] = {
    "Up", "Down", "Left", "Right", "A", "B", "X", "Y", "L", "R", "Start", "Select"};
static Dkc1HostSetting s_setting_items[kSetCount];
static char s_setting_labels[24][32];
/* The Graphics API choices this machine offers, and their kDkc1Api ids. */
static char s_api_choices[160];
static int s_api_menu[kDkc1ApiCount], s_api_menu_count;

static void BuildSettingItems(void) {
  const Dkc1HostSetting fixed[] = {
      [kSetDisplay] = {kDkc1SettingGraphics, kDkc1SettingChoice, "Display",
                       "Flat|CRT television|CRT-Lottes|CRT-Hyllian"},
      [kSetUpscaler] = {kDkc1SettingGraphics, kDkc1SettingChoice, "Upscaler",
                        "Nearest|Bilinear|Reconstruct|Sharp bilinear"},
      [kSetScreen] = {kDkc1SettingGraphics, kDkc1SettingChoice, "Colors",
                      "Raw|CRT|Composite|Trinitron"},
#ifdef DKC1_MOBILE
      [kSetAspect] = {kDkc1SettingGraphics, kDkc1SettingChoice, "Aspect ratio", "4:3|16:9|19.5:9"},
#else
      [kSetAspect] = {kDkc1SettingGraphics, kDkc1SettingChoice, "Aspect ratio", "4:3|16:9"},
#endif
      [kSetScale] = {kDkc1SettingGraphics, kDkc1SettingRange, "Window scale", NULL, 1, 4, 1},
      [kSetFullscreen] = {kDkc1SettingGraphics, kDkc1SettingChoice, "Full screen", "Off|On"},
      [kSetAudio] = {kDkc1SettingAudio, kDkc1SettingChoice, "Sound", "Muted|On"},
      [kSetVolume] = {kDkc1SettingAudio, kDkc1SettingRange, "Volume", NULL, 0, 100, 5},
      [kSetMusic] = {kDkc1SettingAudio, kDkc1SettingRange, "Music volume", NULL, 0, 100, 5},
      [kSetSfx] = {kDkc1SettingAudio, kDkc1SettingRange, "Effects volume", NULL, 0, 100, 5},
      [kSetResetControls] = {kDkc1SettingControls, kDkc1SettingAction,
                             "Reset player 1 to defaults"},
      [kSetTouch] = {kDkc1SettingControls, kDkc1SettingChoice, "Touch controls", "Auto|On|Off"},
      [kSetTouchOpacity] = {kDkc1SettingControls, kDkc1SettingRange, "Touch opacity", NULL,
                            20, 100, 10},
      [kSetPartner] = {kDkc1SettingGameplay, kDkc1SettingChoice,
                       "Partner celebration", "Off|On"},
      [kSetMessages] = {kDkc1SettingGameplay, kDkc1SettingChoice,
                        "On-screen messages", "Normal|Compact|Off"},
      [kSetLauncher] = {kDkc1SettingGameplay, kDkc1SettingChoice,
                        "Start menu at launch", "Off|On"},
      [kSetSlot] = {kDkc1SettingGameplay, kDkc1SettingRange, "Save-state slot", NULL, 1, 5, 1},
      [kSetWall] = {kDkc1SettingGameplay, kDkc1SettingChoice,
                    "Wall extrapolation (restart)", "Off|Experimental"},
  };
  memcpy(s_setting_items, fixed, sizeof fixed);
#ifdef DKC1_MOBILE
  /* No window on a phone: those rows are left out of the menu. */
  s_setting_items[kSetScale].category = kDkc1SettingCategoryCount;
  s_setting_items[kSetFullscreen].category = kDkc1SettingCategoryCount;
#endif
  s_api_choices[0] = 0;
  s_api_menu_count = 0;
  for (int api = 0; api < kDkc1ApiCount; api++) {
    if (!ApiAvailable(api)) continue;
    if (s_api_menu_count)
      SDL_strlcat(s_api_choices, "|", sizeof s_api_choices);
    SDL_strlcat(s_api_choices, kApis[api].label, sizeof s_api_choices);
    s_api_menu[s_api_menu_count++] = api;
  }
  s_setting_items[kSetApi] = (Dkc1HostSetting){
      kDkc1SettingGraphics, kDkc1SettingChoice, "Graphics API (restart)", s_api_choices};
#ifdef DKC1_MOBILE
  /* Phones always use the OpenGL ES presenter (Auto): no API row. */
  s_setting_items[kSetApi].category = kDkc1SettingCategoryCount;
#endif
  for (int i = 0; i < 12; i++) {
    snprintf(s_setting_labels[i], sizeof s_setting_labels[i], "Key: %s", kBindingNames[i]);
    snprintf(s_setting_labels[12 + i], sizeof s_setting_labels[12 + i], "Pad: %s",
             kBindingNames[i]);
    s_setting_items[kSetKey0 + i] = (Dkc1HostSetting){
        kDkc1SettingControls, kDkc1SettingKey, s_setting_labels[i]};
    s_setting_items[kSetPad0 + i] = (Dkc1HostSetting){
        kDkc1SettingControls, kDkc1SettingButton, s_setting_labels[12 + i]};
  }
}

static int SettingGet(int i) {
  const Dkc1GraphicsSettings *g = &s_graphics;
  switch (i) {
    case kSetDisplay: return g->display;
    case kSetUpscaler: return g->upscaler;
    case kSetScreen: return g->screen;
#ifdef DKC1_MOBILE
    case kSetAspect: return g->aspect == kDkc1VideoAspectCustom ? 2
                            : g->aspect != kDkc1VideoAspectNative;
#else
    case kSetAspect: return g->aspect != kDkc1VideoAspectNative; /* 16:9 or automatic */
#endif
    case kSetScale: return g->window_scale;
    case kSetFullscreen: return g->fullscreen;
    case kSetApi:
      for (int k = 0; k < s_api_menu_count; k++)
        if (s_api_menu[k] == g->graphics_api) return k;
      return 0;
    case kSetAudio: return g->audio_enabled;
    case kSetVolume: return g->volume;
    case kSetMusic: return g->music_volume;
    case kSetSfx: return g->sfx_volume;
    case kSetPartner: return g->partner_celebration_optin;
    case kSetMessages: return g->messages;
    case kSetTouch: return g->touch_controls;
    case kSetTouchOpacity: return g->touch_opacity;
    case kSetLauncher: return g->launcher;
    case kSetSlot: return g->state_slot + 1;
    case kSetWall: return g->aquatic_fixes;
    default: break;
  }
  if (i >= kSetKey0 && i < kSetKey0 + 12) return s_controls.keys[0][i - kSetKey0];
  if (i >= kSetPad0 && i < kSetPad0 + 12) return s_controls.pads[0][i - kSetPad0];
  return 0;
}

static void SettingSet(int i, int v) {
  if (i >= kSetKey0 && i < kSetPad0 + 12) {
    if (i < kSetPad0) s_controls.keys[0][i - kSetKey0] = v;
    else s_controls.pads[0][i - kSetPad0] = v;
    Dkc1MacSaveControls(&s_controls);
    return;
  }
  if (i == kSetResetControls) {
    const int keys[12] = {SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT,
        SDL_SCANCODE_RIGHT, SDL_SCANCODE_S, SDL_SCANCODE_Z, SDL_SCANCODE_A,
        SDL_SCANCODE_X, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_RETURN,
        SDL_SCANCODE_RSHIFT};
    const int pads[12] = {12, 13, 14, 15, 2, 1, 4, 3, 10, 11, 7, 5};
    memcpy(s_controls.keys[0], keys, sizeof keys);
    memcpy(s_controls.pads[0], pads, sizeof pads);
    Dkc1MacSaveControls(&s_controls);
    Dkc1ModsNotify("Player 1 controls reset");
    return;
  }
  Dkc1GraphicsSettings g = s_graphics;
  switch (i) {
    case kSetDisplay: g.display = v; break;
    case kSetUpscaler: g.upscaler = v; break;
    case kSetScreen: g.screen = v; break;
#ifdef DKC1_MOBILE
    /* 19.5:9 is the host's custom width (kDkc1Mobile195x9Width). */
    case kSetAspect: g.aspect = v == 2 ? kDkc1VideoAspectCustom
                              : v ? kDkc1VideoAspect16x9 : kDkc1VideoAspectNative; break;
#else
    case kSetAspect: g.aspect = v ? kDkc1VideoAspect16x9 : kDkc1VideoAspectNative; break;
#endif
    case kSetScale: g.window_scale = v; break;
    case kSetFullscreen: g.fullscreen = v; break;
    case kSetApi:
      if (v < 0 || v >= s_api_menu_count) return;
      g.graphics_api = s_api_menu[v];
      if (g.graphics_api != s_graphics.graphics_api) {
        char note[96];
        snprintf(note, sizeof note, "Graphics API: %s after a restart",
                 kApis[g.graphics_api].label);
        Dkc1ModsNotify(note);
      }
      break;
    case kSetAudio: g.audio_enabled = v; break;
    case kSetVolume: g.volume = v; break;
    case kSetMusic: g.music_volume = v; break;
    case kSetSfx: g.sfx_volume = v; break;
    case kSetPartner: g.partner_celebration_optin = v; Dkc1SetPartnerCelebration(v != 0); break;
    case kSetMessages: g.messages = v; break;
    case kSetTouch: g.touch_controls = v; break;
    case kSetTouchOpacity: g.touch_opacity = v; break;
    case kSetLauncher: g.launcher = v; break;
    case kSetSlot: g.state_slot = v - 1; break;
    case kSetWall: g.aquatic_fixes = v; break;
    default: return;
  }
  Dkc1MacApplyGraphics(&g);
}

static void SettingDescribe(int i, char *out, size_t size) {
  const int v = SettingGet(i);
  if (i >= kSetKey0 && i < kSetKey0 + 12) {
    const char *name = v > 0 ? SDL_GetScancodeName((SDL_Scancode)v) : "";
    snprintf(out, size, "%s", name && *name ? name : "None");
  } else if (DKC1_PAD_IS_BUTTON(v)) {
    static const char *const names[] = {"A", "B", "X", "Y", "Back", "Guide",
        "Start", "L3", "R3", "LB", "RB", "D-Up", "D-Down", "D-Left", "D-Right"};
    const int code = DKC1_PAD_BUTTON_CODE(v);
    if (code >= 0 && code < 15) snprintf(out, size, "%s", names[code]);
    else snprintf(out, size, "Button %d", code);
  } else if (DKC1_PAD_IS_AXIS(v)) {
    static const char *const axes[] = {"Left X", "Left Y", "Right X", "Right Y", "LT", "RT"};
    const int code = DKC1_PAD_AXIS_CODE(v);
    snprintf(out, size, "%s%s", code < 6 ? axes[code] : "Axis",
             code < 4 ? (DKC1_PAD_AXIS_POSITIVE(v) ? "+" : "-") : "");
  } else {
    snprintf(out, size, "None");
  }
}

static const Dkc1HostSettings s_host_settings = {
    s_setting_items, kSetCount, SettingGet, SettingSet, SettingDescribe};

static void QuitFromMenu(void) { s_running = 0; }

/* The start menu opens before the first frame, as the setting asks, unless
 * DKC1_LAUNCHER says otherwise or a test or replay drives this run. */
static int LauncherWanted(void) {
  const char *env = getenv("DKC1_LAUNCHER");
  if (env && *env) return env[0] != '0';
  static const char *const automation[] = {
      "DKC1_SAVESTATE_INPUT", "DKC1_SUPERZSNES_STATE", "DKC1_STARTUP_SCRIPT",
      "SNESRECOMP_INPUT_PLAY", "DKC1_SMOKE_TEST_FRAMES", "DKC1_MODS_MENU",
      "DKC1_MODS_CONSOLE", "DKC1_START_PAUSED", "DKC1_ASSIST_TEST_INPUT"};
  for (size_t i = 0; i < sizeof automation / sizeof *automation; i++) {
    const char *v = getenv(automation[i]);
    if (v && *v) return 0;
  }
  return s_graphics.launcher;
}

/* The start menu's live scene plays its own music: while it is shown, its
 * audio goes to the device as the game's would. While it loads hidden, many
 * frames run in one tick: that is fast-forward for the engine's audio, and
 * the device is paused with its queue cleared. Leaving fast-forward trims the
 * engine's sample ring (filled to the top by the hidden frames, which kept
 * about 230 ms of stale audio and a sharp servo for some 18 s) and fades in;
 * the host timeline starts afresh too. */
static void SceneAudio(bool live) {
  bool was_live = s_scene_audio_live;
  if (live && Dkc1TitleSceneTakeReshown()) {
    /* A level entry fits in one tick, and loading the map snapshot clears
     * the engine's fast-forward flag, so the hidden stretch is marked here,
     * when the scene shows again: also when the old level ended and the new
     * one came up within the same tick. */
    RtlAudioSetFastForward(true);
    ResetAudioTimeline();
  }
  s_scene_gain = live ? Dkc1TitleSceneAudioGain() : 1.0f;
  if (live) {
    RtlAudioSetFastForward(false);
    PumpAudio();
  } else if (was_live && s_audio_device) {
    SDL_ClearQueuedAudio(s_audio_device);
    SDL_PauseAudioDevice(s_audio_device, 1);
  }
  s_scene_audio_live = live;
}

/* Play or Quit while the scene is heard: end its music with a short fade
 * instead of a cut. One more block of the scene's audio (the engine still
 * holds it) is queued fading to zero, and the device plays out its queue
 * before the scene is torn down; ResetAudioTimeline then finds it empty. */
static void SceneAudioFadeOut(void) {
  if (!s_scene_audio_live || !s_audio_device || !s_audio_started) return;
  s_scene_audio_live = false;
  s_scene_gain = 0.0f; /* PumpAudio ramps from the current gain to 0 */
  const double saved_ratio = s_audio_ratio;
  PumpAudio();
  s_audio_ratio = saved_ratio;
  const Uint32 deadline = SDL_GetTicks() + 300;
  while (SDL_GetQueuedAudioSize(s_audio_device) > 0 &&
         !SDL_TICKS_PASSED(SDL_GetTicks(), deadline))
    SDL_Delay(2);
  SDL_PauseAudioDevice(s_audio_device, 1);
}

/* The start menu's live scene ends before the player's game runs a frame. */
static void StopTitleScene(void) {
  if (!Dkc1TitleSceneActive()) return;
  SceneAudioFadeOut();
  s_scene_audio_live = false;
  s_scene_gain = s_scene_gain_applied = 1.0f;
  Dkc1TitleSceneStop();
  Dkc1ModMenuSetLauncherLive(false);
  Dkc1BeginDrawing(s_pixels, (size_t)s_width * 4);
}

static void OverlayMenuInput(int action) {
  Dkc1ModMenuInput(action);
  if (!Dkc1ModMenuIsOpen()) {
    StopTitleScene();
    OverlayMenuClosed();
  }
  SyncTextInput();
}

static void OpenPauseMenu(int graphics_page) {
#if defined(__linux__) || defined(DKC1_IOS)
  (void)graphics_page;
  OpenOverlayMenu();
  return;
#endif
  if (Dkc1MacPauseMenuIsOpen()) return;
  SDL_SysWMinfo window; SDL_VERSION(&window.version);
  if (!SDL_GetWindowWMInfo(s_window,&window)) return;
  int was_paused=s_paused;
  s_paused=1; s_step_once=0; StopControllerRumble();
  if (s_audio_device) SDL_PauseAudioDevice(s_audio_device,1);
  s_graphics.aspect=HostAspect(); s_graphics.edge=Dkc1VideoGetEdgePolicy();
  s_graphics.fullscreen=s_fullscreen;
  // Discard older packets so the menu rests on the latest completed image.
  Dkc1MacMetalPresenterFlush(); Present(); UpdateTitle();
  int resume=Dkc1MacShowPauseMenu(
#ifdef _WIN32
      window.info.win.window,
#elif defined(__linux__) || defined(DKC1_IOS)
      s_window,
#else
      window.info.cocoa.window,
#endif
      &s_graphics,&s_controls,graphics_page);
  s_paused=resume ? 0 : was_paused; ResetAudioTimeline();
  s_host_actions=s_previous_host_actions=0; s_input_release_gate=1;
  s_reanchor_pacer=1;
  SDL_FlushEvent(SDL_KEYDOWN); SDL_FlushEvent(SDL_KEYUP);
  Dkc1MacMetalPresenterSetActive(1); Present(); UpdateTitle();
}

/* Shift+F10 steps through flat, the project's CRT tube model, CRT-Lottes
 * and CRT-Hyllian. Hosts without a pause menu (Linux) have no other way to
 * pick one; the choice is saved with the graphics settings. */
static void CycleDisplayFilter(void) {
  if (!s_gl_presenter && !s_metal_presenter_active) {
    snprintf(s_status, sizeof s_status,
             "CRT filters need the OpenGL presenter");
    return;
  }
  Dkc1GraphicsSettings next = s_graphics;
  const int count = s_gl_presenter ? kDkc1DisplayCount : kDkc1DisplayCrt + 1;
  next.display = (next.display + 1) % count;
  Dkc1MacApplyGraphics(&next);
  snprintf(s_status, sizeof s_status, "filter: %s",
           Dkc1CrtDisplayName(s_graphics.display));
  static const char *const kNames[] = {"Flat", "CRT television", "CRT-Lottes", "CRT-Hyllian"};
  char note[64];
  snprintf(note, sizeof note, "Filter: %s",
           s_graphics.display >= 0 && s_graphics.display < 4 ? kNames[s_graphics.display] : "?");
  Dkc1ModsNotify(note);
}

static int ModKeyScancode(const char *name) {
  const SDL_Scancode code = SDL_GetScancodeFromName(name);
  return code == SDL_SCANCODE_UNKNOWN ? -1 : (int)code;
}

static void ModRumble(float strength, int milliseconds) {
  if (!s_controller) return;
  const Uint16 v = (Uint16)(strength * 0xffff);
  (void)SDL_GameControllerRumble(s_controller, v, v, (Uint32)milliseconds);
}

/* The mod console (key left of 1, or F8 while not paused): typed text
 * goes to /commands; everything else is held back from the game. */
static void ToggleModConsole(void) {
  if (Dkc1ModConsoleIsOpen()) {
    Dkc1ModConsoleClose();
    SDL_StopTextInput();
  } else if (!Dkc1ModMenuIsOpen()) {
    Dkc1ModConsoleOpen();
    if (Dkc1ModConsoleIsOpen()) {
      SDL_StartTextInput();
      /* Drop the character typed by the key that opened the console. */
      SDL_PumpEvents();
      SDL_FlushEvent(SDL_TEXTINPUT);
    }
  }
}

static bool HandleConsoleKey(SDL_Scancode scancode, SDL_Keycode key) {
  if (scancode == SDL_SCANCODE_GRAVE) {
    ToggleModConsole();
    return true;
  }
  if (!Dkc1ModConsoleIsOpen()) return false;
  switch (key) {
    case SDLK_RETURN: case SDLK_KP_ENTER:
      Dkc1ModConsoleKey(kDkc1ConsoleEnter); break;
    case SDLK_BACKSPACE: Dkc1ModConsoleKey(kDkc1ConsoleBackspace); break;
    case SDLK_UP: Dkc1ModConsoleKey(kDkc1ConsoleUp); break;
    case SDLK_DOWN: Dkc1ModConsoleKey(kDkc1ConsoleDown); break;
    case SDLK_ESCAPE: ToggleModConsole(); break;
    default: break;
  }
  return true;
}

static void HandleKey(SDL_Keycode key, SDL_Keymod mod) {
  if (Dkc1ModMenuIsOpen() && Dkc1ModMenuWantsText()) {
    /* Typed characters arrive as SDL_TEXTINPUT; only editing keys here. */
    switch (key) {
      case SDLK_RETURN: case SDLK_KP_ENTER: OverlayMenuInput(kDkc1ModMenuAccept); break;
      case SDLK_TAB: OverlayMenuInput(kDkc1ModMenuDown); break;
      case SDLK_UP: OverlayMenuInput(kDkc1ModMenuUp); break;
      case SDLK_DOWN: OverlayMenuInput(kDkc1ModMenuDown); break;
      case SDLK_BACKSPACE: OverlayMenuInput(kDkc1ModMenuErase); break;
      case SDLK_ESCAPE: OverlayMenuInput(kDkc1ModMenuBack); break;
      default: break;
    }
    return;
  }
  if (Dkc1ModMenuIsOpen()) {
    switch (key) {
      case SDLK_UP: OverlayMenuInput(kDkc1ModMenuUp); return;
      case SDLK_DOWN: OverlayMenuInput(kDkc1ModMenuDown); return;
      case SDLK_LEFT: OverlayMenuInput(kDkc1ModMenuLeft); return;
      case SDLK_RIGHT: OverlayMenuInput(kDkc1ModMenuRight); return;
      case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
        OverlayMenuInput(kDkc1ModMenuAccept); return;
      case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_AC_BACK:
        OverlayMenuInput(kDkc1ModMenuBack); return;
      default: break;
    }
    if (key != SDLK_F5) return;
  }
  if (key == SDLK_F5) {
    Dkc1ModsReload();
    return;
  }
  if ((mod & KMOD_GUI) && key == SDLK_q) {
    s_running = 0;
  } else if ((mod & KMOD_ALT) && key == SDLK_RETURN) {
    SetFullscreen(!s_fullscreen);
  } else if (key == SDLK_ESCAPE && (mod & KMOD_SHIFT)) {
    /* Windows and macOS keep their native pause menu on Esc; Shift+Esc
     * opens the mods menu everywhere. */
    OpenOverlayMenu();
  } else if (key == SDLK_ESCAPE || key == SDLK_AC_BACK) {
#ifdef DKC1_MOBILE
    OpenPauseMenu(0); /* Android's Back too: there is no window to leave */
#else
    if (s_fullscreen) {
      SetFullscreen(0);
    } else {
      OpenPauseMenu(0);
    }
#endif
  } else if (key == SDLK_F1) {
    Dkc1DebugSetProvenanceOverlay(!Dkc1DebugProvenanceOverlay());
  } else if (key == SDLK_F2) {
    Dkc1DebugSetLayerMask(0xff);
  } else if (key >= SDLK_F3 && key <= SDLK_F6) {
    static const uint8_t masks[] = {0x01, 0x02, 0x04, 0x10};
    Dkc1DebugSetLayerMask(masks[key - SDLK_F3]);
  } else if (key == SDLK_F7) {
    s_paused = !s_paused;
    if (s_paused) {
      StopControllerRumble();
      if (s_audio_device)
        SDL_PauseAudioDevice(s_audio_device, 1);
    } else {
      ResetAudioTimeline();
    }
    s_step_once = 0;
    s_reanchor_pacer = 1;
  } else if (key == SDLK_F8 && s_paused) {
    s_step_once = 1;
  } else if (key == SDLK_F9) {
    ExportRepro();
  } else if (key == SDLK_F10 && (mod & KMOD_SHIFT)) {
    CycleDisplayFilter();
  } else if (key == SDLK_F10) {
    /* F10 toggles the two supported shapes. The window-following "auto"
     * width is experimental (DKC1_ASPECT=auto): very wide views exhaust the
     * cartridge's eight sprite palettes and change enemy behaviour. */
    SetAspectMode(HostAspect() == kDkc1VideoAspectNative
                      ? kDkc1VideoAspect16x9
                      : kDkc1VideoAspectNative);
  } else if (key == SDLK_F11 || ((mod & KMOD_GUI) && key == SDLK_s)) {
    QuickSave();
  } else if (key == SDLK_F12 || ((mod & KMOD_GUI) && key == SDLK_l)) {
    QuickLoad();
  }
  UpdateTitle();
}

void Dkc1MacMenuCommand(int command) {
  switch (command) {
#ifdef _WIN32
    case kDkc1MacMenuToggleHaptics:
      s_haptics_enabled = !s_haptics_enabled;
      if (s_haptics_enabled && !HapticWorkerStart()) {
        s_haptics_enabled = 0;
        ShowError("Controller rumble", SDL_GetError());
      }
      if (!s_haptics_enabled) StopControllerRumble();
      Dkc1WindowsSetHaptics(s_haptics_enabled);
      snprintf(s_status, sizeof s_status, "controller stomp haptics %s",
               s_haptics_enabled ? "on" : "off");
      break;
    case kDkc1MacMenuTestHaptics:
      if (!s_haptics_enabled) break;
      if (!s_controller || !SDL_GameControllerHasRumble(s_controller)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION,"Controller rumble",
            "Connect a game controller with rumble support to test enemy-stomp feedback.",s_window);
      } else {
        PulseStompHaptic();
      }
      break;
#endif
    case kDkc1MacMenuUpscalerReconstruct:
    case kDkc1MacMenuDisplayFlat:
    case kDkc1MacMenuDisplayCrt:
    case kDkc1MacMenuDisplayLottes:
    case kDkc1MacMenuDisplayHyllian:
    case kDkc1MacMenuScreenRaw:
    case kDkc1MacMenuScreenCrt:
    case kDkc1MacMenuScreenComposite:
    case kDkc1MacMenuScreenTrinitron: {
      Dkc1GraphicsSettings next=s_graphics;
      if (command==kDkc1MacMenuUpscalerReconstruct) next.upscaler=kDkc1UpscalerReconstruct;
      else if (command==kDkc1MacMenuDisplayFlat) next.display=kDkc1DisplayFlat;
      else if (command==kDkc1MacMenuDisplayCrt) next.display=kDkc1DisplayCrt;
      else if (command==kDkc1MacMenuDisplayLottes) next.display=kDkc1DisplayLottes;
      else if (command==kDkc1MacMenuDisplayHyllian) next.display=kDkc1DisplayHyllian;
      else next.screen=command-kDkc1MacMenuScreenRaw;
      Dkc1MacApplyGraphics(&next); return;
    }
    case kDkc1MacMenuGraphics:
      OpenPauseMenu(1);
      return;
    case kDkc1MacMenuPauseMenu:
      OpenPauseMenu(0);
      return;
    case kDkc1MacMenuControls:
      StopControllerRumble();
      if (s_audio_device) SDL_PauseAudioDevice(s_audio_device, 1);
      Dkc1MacEditControls(&s_controls);
      if (!s_controls.assist_enabled) ClearRewind();
      ResetAudioTimeline();
      s_host_actions = s_previous_host_actions = 0;
      s_reanchor_pacer = 1;
      break;
    case kDkc1MacMenuQuit:
      s_running = 0;
      break;
    case kDkc1MacMenuPause:
      s_paused = !s_paused;
      if (s_paused) {
        StopControllerRumble();
        if (s_audio_device)
          SDL_PauseAudioDevice(s_audio_device, 1);
      } else {
        ResetAudioTimeline();
      }
      s_step_once = 0;
      s_reanchor_pacer = 1;
      break;
    case kDkc1MacMenuStep:
      if (s_paused)
        s_step_once = 1;
      break;
    case kDkc1MacMenuQuickSave:
      QuickSave();
      return;
    case kDkc1MacMenuQuickLoad:
      QuickLoad();
      return;
    case kDkc1MacMenuExportRepro:
      ExportRepro();
      return;
    case kDkc1MacMenuResetGame:
      ResetGame();
      break;
    case kDkc1MacMenuRetroAchievements:
      OpenOverlayMenu();
      Dkc1ModMenuOpenRetroAchievements();
      SyncTextInput();
      return;
    case kDkc1MacMenuToggleBabyKong:
      /* Removed: Baby Kong (Kiddy) is no longer offered; the menu item is
       * gone, so this is unreachable. */
      break;
    case kDkc1MacMenuChooseBabyKongRom:
      break;
    case kDkc1MacMenuToggleDixie:
      /* The Dixie mod is a full recompilation variant: toggling persists the
       * choice and relaunches the sibling executable (see dkc1_dixie_mod.h).
       * In the variant build this item switches back to stock. No ROM picker
       * is needed: the variant synthesizes the modded image from the same
       * clean-ROM argument. */
      if (Dkc1DixieIsVariant()) {
        Dkc1DixieSwitchAndRelaunch(0, "dkc1_dixie_desktop.exe",
                                   "DKC1Recomp.exe", s_status,
                                   sizeof s_status);
      } else if (!Dkc1DixieSavedEnabled()) {
        Dkc1DixieSwitchAndRelaunch(1, "dkc1_dixie_desktop.exe",
                                   "DKC1Recomp.exe", s_status,
                                   sizeof s_status);
      } else {
        Dkc1DixieSetEnabled(0);
        snprintf(s_status, sizeof s_status,
                 "Dixie Kong Country will stay off from now on");
      }
      break;
    case kDkc1MacMenuChooseDixieRom:
      /* Removed: the mod ROM is synthesized; there is nothing to pick. */
      break;
    case kDkc1MacMenuChooseMusicPack: {
      char *path = Dkc1MacChooseMsu1();
      if (path) {
        snprintf(s_status, sizeof s_status,
                 "music pack installed; restart DKC1Recomp to apply");
        free(path);
      }
      break;
    }
    case kDkc1MacMenuDisableMusicPack:
      Dkc1MacClearMsu1();
      snprintf(s_status, sizeof s_status,
               "replacement music disabled after restart");
      break;
    case kDkc1MacMenuFullscreen:
      SetFullscreen(!s_fullscreen);
      return;
    case kDkc1MacMenuFullscreenSmooth:
      SetFullscreenScaling(kDkc1MacFullscreenSmooth);
      return;
    case kDkc1MacMenuFullscreenSharpBilinear:
      SetFullscreenScaling(kDkc1MacFullscreenSharpBilinear);
      return;
    case kDkc1MacMenuFullscreenPixelSharp:
      SetFullscreenScaling(kDkc1MacFullscreenPixelSharp);
      return;
    case kDkc1MacMenuAspectNative:
      SetAspectMode(kDkc1VideoAspectNative);
      return;
    case kDkc1MacMenuAspect16x10:
      SetAspectMode(kDkc1VideoAspect16x10);
      return;
    case kDkc1MacMenuAspect16x9:
      SetAspectMode(kDkc1VideoAspect16x9);
      return;
    case kDkc1MacMenuEdgeReflect:
      SetEdgePolicy(kDkc1EdgeReflect);
      return;
    case kDkc1MacMenuEdgeBars:
      SetEdgePolicy(kDkc1EdgeBars);
      return;
    case kDkc1MacMenuEdgeShift:
      SetEdgePolicy(kDkc1EdgeShift);
      return;
    case kDkc1MacMenuEdgeGlide:
      SetEdgePolicy(kDkc1EdgeGlide);
      return;
    case kDkc1MacMenuLayerComposite:
      Dkc1DebugSetLayerMask(0xff);
      break;
    case kDkc1MacMenuLayerBg1:
      Dkc1DebugSetLayerMask(0x01);
      break;
    case kDkc1MacMenuLayerBg2:
      Dkc1DebugSetLayerMask(0x02);
      break;
    case kDkc1MacMenuLayerBg3:
      Dkc1DebugSetLayerMask(0x04);
      break;
    case kDkc1MacMenuLayerObj:
      Dkc1DebugSetLayerMask(0x10);
      break;
    case kDkc1MacMenuProvenance:
      Dkc1DebugSetProvenanceOverlay(!Dkc1DebugProvenanceOverlay());
      break;
    default:
      return;
  }
  UpdateTitle();
}

static void PollEvents(void) {
#ifdef _WIN32
  Dkc1WindowsEvent(NULL);
#endif
  RunTouchTestEvents();
  Dkc1TouchUpdate(SDL_GetTicks() / 1000.0);
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
#ifdef _WIN32
    Dkc1WindowsEvent(&event);
#endif
    switch (event.type) {
      case SDL_QUIT:
        s_running = 0;
        break;
      case SDL_APP_WILLENTERBACKGROUND:
        /* Phones: the app may be suspended; stop sound and let go of any
         * held touch. Saves were already written as the game made them. */
        Dkc1TouchCancel();
        StopControllerRumble();
        if (s_audio_device) SDL_PauseAudioDevice(s_audio_device, 1);
        break;
      case SDL_APP_DIDENTERFOREGROUND:
        ResetAudioTimeline();
        s_reanchor_pacer = 1;
        break;
      case SDL_KEYDOWN:
        if (Dkc1ModMenuIsCapturing()) {
          /* A Controls row waits for its new binding; Esc cancels. */
          if (event.key.repeat) break;
          if (event.key.keysym.scancode == SDL_SCANCODE_ESCAPE) Dkc1ModMenuCapture(0);
          else if (Dkc1ModMenuCaptureWantsKey())
            Dkc1ModMenuCapture((int)event.key.keysym.scancode);
          break;
        }
        if (HandleConsoleKey(event.key.keysym.scancode, event.key.keysym.sym))
          break;
        if (!event.key.repeat)
          HandleKey(event.key.keysym.sym, event.key.keysym.mod);
        break;
      case SDL_TEXTINPUT:
        if (Dkc1ModConsoleIsOpen()) Dkc1ModConsoleText(event.text.text);
        else if (Dkc1ModMenuWantsText()) Dkc1ModMenuText(event.text.text);
        break;
      case SDL_CONTROLLERBUTTONDOWN:
        if (Dkc1ModMenuIsCapturing()) {
          if (!Dkc1ModMenuCaptureWantsKey())
            Dkc1ModMenuCapture(DKC1_PAD_BUTTON(event.cbutton.button));
          break;
        }
        if (Dkc1ModMenuIsOpen()) {
          switch (event.cbutton.button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP: OverlayMenuInput(kDkc1ModMenuUp); break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: OverlayMenuInput(kDkc1ModMenuDown); break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT: OverlayMenuInput(kDkc1ModMenuLeft); break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: OverlayMenuInput(kDkc1ModMenuRight); break;
            case SDL_CONTROLLER_BUTTON_A: OverlayMenuInput(kDkc1ModMenuAccept); break;
            case SDL_CONTROLLER_BUTTON_B: case SDL_CONTROLLER_BUTTON_START:
            case SDL_CONTROLLER_BUTTON_GUIDE:
              OverlayMenuInput(kDkc1ModMenuBack); break;
            default: break;
          }
        }
        break;
      case SDL_FINGERDOWN:
      case SDL_FINGERMOTION:
      case SDL_FINGERUP:
        TouchFinger(&event.tfinger, event.type);
        break;
      case SDL_CONTROLLERDEVICEADDED:
        OpenFirstController();
        break;
      case SDL_CONTROLLERDEVICEREMOVED:
        ControllerRemoved(event.cdevice.which);
        break;
      case SDL_WINDOWEVENT:
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
          Dkc1MacMetalPresenterSetActive(1);
        } else if (event.window.event == SDL_WINDOWEVENT_RESTORED ||
                   event.window.event == SDL_WINDOWEVENT_SHOWN) {
          Dkc1MacMetalPresenterSetActive(1);
        } else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                   event.window.event == SDL_WINDOWEVENT_MINIMIZED ||
                   event.window.event == SDL_WINDOWEVENT_HIDDEN) {
          Dkc1MacMetalPresenterSetActive(0);
          Dkc1TouchCancel();
        }
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ||
            event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
            event.window.event == SDL_WINDOWEVENT_RESIZED ||
            event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
            event.window.event == SDL_WINDOWEVENT_RESTORED)
          s_reanchor_pacer = 1;
        if (s_aspect_auto &&
            (event.window.event == SDL_WINDOWEVENT_RESIZED ||
             event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
             event.window.event == SDL_WINDOWEVENT_RESTORED ||
             event.window.event == SDL_WINDOWEVENT_MAXIMIZED))
          s_auto_width_pending = 1;
        break;
      default:
        break;
    }
  }
  UpdateAutoRenderWidth();
  UpdateSides();
  TouchMenuStep();
}

static void Cleanup(uint8_t *rom) {
#if defined(DKC1_HAVE_LUA) && !defined(DKC1_MOBILE)
  Dkc1BotsSet(0, NULL, 0);
#endif
  Dkc1AchievementsShutdown();
  Dkc1ModsShutdown();
#ifdef _WIN32
  Dkc1WindowsDetach();
  Dkc1WindowsGraphicsClose();
#elif defined(DKC1_GL_PRESENTER)
  if (s_gl_presenter)
    Dkc1WindowsGraphicsClose();
#endif
  char error[256];
  if (!Dkc1WramDumpClose(&s_wram_dump, error, sizeof error))
    fprintf(stderr, "wram_dump: %s\n", error);
  Dkc1DebugDumpClose();
  Dkc1FlightRecorderClose();
  Dkc1InputPlaybackFree(&s_input_playback);
  Dkc1InputPlaybackFree(&s_assist_test_input);
  if (s_assist_test_log) fclose(s_assist_test_log);
  ClearRewind();
  Dkc1MacDisplayLinkStop();
  s_display_link_active = 0;
  Dkc1MacMetalPresenterStop();
  s_metal_presenter_active = 0;
  HapticWorkerStop();
  for (int i = 0; i < 2; i++) if (s_controllers[i]) {
    (void)SDL_GameControllerRumble(s_controllers[i], 0, 0, 0);
    SDL_GameControllerClose(s_controllers[i]);
  }
  Dkc1Msu1Close(s_msu1);
  s_msu1 = NULL;
  Dkc1BabyKongUnload();
  if (s_audio_device)
    SDL_CloseAudioDevice(s_audio_device);
  FreeTouchTextures();
  if (s_texture)
    SDL_DestroyTexture(s_texture);
  if (s_renderer)
    SDL_DestroyRenderer(s_renderer);
  if (s_window)
    SDL_DestroyWindow(s_window);
  free(rom);
  SDL_Quit();
}

int main(int argc, char **argv) {
  SDL_SetMainReady();
#if defined(DKC1_HAVE_LUA) && !defined(DKC1_MOBILE)
  if (Dkc1BotRequested(argc, argv)) return Dkc1BotMain(argc, argv);
#endif
#ifdef DKC1_IOS
  /* Everything lives in the app's Documents folder, which the Files app
   * shows ("On My iPhone > Banana Slamma"): the ROM goes there, and saves,
   * settings and mods are kept there. */
  {
    static char documents[PATH_MAX];
    const char *home = getenv("HOME");
    snprintf(documents, sizeof documents, "%s/Documents", home ? home : ".");
    setenv("DKC1_USER_DIR", documents, 0);
  }
#elif defined(__ANDROID__)
  /* Saves, settings, the ROM copy and the player's mods live in the app's
   * external files folder (Android/data/<package>/files, reachable over
   * USB), or its internal folder when there is no external storage. */
  {
    const char *dir = SDL_AndroidGetExternalStoragePath();
    if (!dir) dir = SDL_AndroidGetInternalStoragePath();
    if (dir) setenv("DKC1_USER_DIR", dir, 0);
  }
  SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
#endif
#ifdef DKC1_MOBILE
  SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#ifdef DKC1_IOS
  SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
#endif
  SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
  /* A phone shows the pad from the start (Auto still hides it while a
   * controller plays). */
  Dkc1TouchShow();
#endif
  /* Optional Dixie Kong Country mod: when the persisted setting is on, this
   * stock build hands the session to the sibling variant executable before
   * SDL starts. */
  {
    char note[256];
    if (Dkc1DixieHandoffCheck(argc, argv, "dkc1_dixie_desktop.exe", note,
                              sizeof note)) {
      return 0; /* the variant executable owns the session */
    }
    if (note[0]) fprintf(stderr, "dixie mod: %s\n", note);

#ifdef DKC1_DIXIE_VARIANT
  /* The mod's sprite-DMA queue emits zero-size entries that the
   * hack's target emulator dropped; guard VRAM from the stomps.
   * (See dma_set_zero_size_vram_noop in snes/dma.h.) */
  dma_set_zero_size_vram_noop(1);
#endif
  }
#if defined(__APPLE__)
  (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(_WIN32)
  SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS","permonitorv2");
#endif
  /* A native macOS fullscreen Space constrains SDL to the panel's inset safe
   * area (3949x2464 on the target 4112x2658 MacBook display). Set this before
   * the Cocoa video backend initializes so FULLSCREEN_DESKTOP uses the full
   * borderless drawable instead. */
  SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
  /* Testing the touch controls without a touch screen: the mouse sends
   * finger events (one finger). */
  if (getenv("DKC1_TOUCH_MOUSE") && strcmp(getenv("DKC1_TOUCH_MOUSE"), "1") == 0)
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
    fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
    return 3;
  }
#ifdef DKC1_MOBILE
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#elif defined(__linux__)
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                      SDL_GL_CONTEXT_PROFILE_CORE);
  if (argc > 1 && strcmp(argv[1], "--graphics-test") == 0) {
    const int result = Dkc1WindowsGraphicsTest();
    SDL_Quit();
    return result;
  }
#endif
#ifdef _WIN32
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
  if (argc>1 && strcmp(argv[1],"--graphics-test")==0) {
    int result=Dkc1WindowsGraphicsTest(); SDL_Quit(); return result;
  }
  if (argc>1 && strcmp(argv[1],"--haptics-test")==0) {
    int result=HapticOutputTest(); SDL_Quit(); return result;
  }
  if (argc==3 && strcmp(argv[1],"--platform-test")==0) {
    int result=Dkc1WindowsPlatformTest(argv[2]); SDL_Quit(); return result;
  }
#endif

  char rom_path[PATH_MAX] = {0};
  if (!ResolveRomPath(argc, argv, rom_path)) {
    SDL_Quit();
    return 0;
  }

  Dkc1DixieSetRomPath(rom_path);
  {
    char note[256];
    /* A no-argument launch only has a ROM after the picker/cache resolves it. */
    if (Dkc1DixieHandoffCheck(0, NULL, "dkc1_dixie_desktop.exe", note,
                            sizeof note)) {
      SDL_Quit();
      return 0;
    }
    if (note[0]) fprintf(stderr, "dixie mod: %s\n", note);
  }

  size_t rom_size = 0;
  char rom_error[192];
#ifdef DKC1_DIXIE_VARIANT
  uint8_t *rom = Dkc1DixieLoadRom(rom_path, &rom_size, rom_error,
                                  sizeof rom_error);
#else
  uint8_t *rom =
      Dkc1ReadVerifiedRom(rom_path, &rom_size, rom_error, sizeof rom_error);
#endif
  if (!rom) {
    char message[PATH_MAX + 256];
    snprintf(message, sizeof message, "%s\n\n%s", rom_error, rom_path);
    ShowError("Unsupported DKC1 ROM", message);
    SDL_Quit();
    return 2;
  }

#ifndef DKC1_DIXIE_VARIANT
  /* Before the MSU-1 mute patch: achievements identify the stock ROM. */
  Dkc1AchievementsHashRom(rom, rom_size);
#endif
  char *music_pack_path = ConfiguredMusicPackPath();
  if (music_pack_path) {
    s_msu1 = Dkc1Msu1Open(music_pack_path, rom_error, sizeof rom_error);
    if (!s_msu1 ||
        !Dkc1Msu1ApplySpcMusicMute(rom, rom_size,
                                   rom_error, sizeof rom_error)) {
      fprintf(stderr, "warning: MSU-1 music disabled: %s\n", rom_error);
      Dkc1Msu1Close(s_msu1);
      s_msu1 = NULL;
    } else {
      fprintf(stderr, "msu1: replacement music active from %s\n",
              music_pack_path);
    }
    free(music_pack_path);
  }

  PrepareUserDirectory();
  Dkc1MacLoadGraphics(&s_graphics);
  Dkc1SetPartnerCelebration(s_graphics.partner_celebration_optin != 0);
  Dkc1ModsSetMessageStyle(s_graphics.messages);
  Dkc1TouchSetMode(s_graphics.touch_controls);
  Dkc1TouchSetOpacity(s_graphics.touch_opacity);
  Dkc1DesktopColorFilterInit(&s_color_filter,s_graphics.screen);
  const char *aspect = getenv("DKC1_ASPECT");
  const char *widescreen = getenv("DKC1_WIDESCREEN");
  if (aspect && strcmp(aspect, "4:3") == 0)
    Dkc1VideoSetAspect(kDkc1VideoAspectNative);
  else if (aspect && strcmp(aspect,"16:9")==0)
    Dkc1VideoSetAspect(kDkc1VideoAspect16x9);
  else if (aspect && strcmp(aspect,"auto")==0)
    s_aspect_auto = 1;
  else if (widescreen)
    Dkc1VideoSetWidescreen(*widescreen!='0');
  else
    Dkc1VideoSetAspect(s_graphics.aspect == kDkc1VideoAspectNative
                           ? kDkc1VideoAspectNative
                           : kDkc1VideoAspect16x9);
#ifdef DKC1_MOBILE
  /* A phone has no windowed mode: the picture always fits the screen, at
   * 4:3, 16:9 or the fixed 19.5:9 width (saved as the custom aspect). */
  s_fullscreen = 1;
  s_graphics.fullscreen = 1;
  if (!aspect && !widescreen && s_graphics.aspect == kDkc1VideoAspectCustom)
    s_aspect_auto = 1;
#endif
  /* Auto starts at the 16:9 preset; the first window size settles it. */
  if (s_aspect_auto) {
    Dkc1VideoSetAspect(kDkc1VideoAspect16x9);
    s_auto_width_pending = 1;
  }
  s_graphics.aspect=HostAspect();
  {
    /* Level-wall presentation: the View menu's saved choice (glide when
     * never set), overridden by DKC1_WIDESCREEN_EDGE for this run only. */
    Dkc1VideoSetEdgePolicy(Dkc1MacSavedWidescreenEdge());
    const char *edge_text = getenv("DKC1_WIDESCREEN_EDGE");
    Dkc1EdgePolicy edge_policy;
    if (edge_text && *edge_text &&
        Dkc1EdgePolicyFromName(edge_text, &edge_policy))
      Dkc1VideoSetEdgePolicy(edge_policy);
    /* Keep the settings copy in step: re-applying graphics settings (a
     * filter change) must not restore a stale saved policy mid-session. */
    s_graphics.edge = Dkc1VideoGetEdgePolicy();
  }
  {
    /* Desktop default: blurred ambient side bars on fixed screens. */
    const char *fill = getenv("DKC1_PILLARBOX");
    Dkc1VideoSetPillarboxFill(fill && strcmp(fill, "black") == 0
                                  ? kDkc1PillarboxBlack
                                  : kDkc1PillarboxBlur);
  }
  Dkc1VideoSetRom(rom, rom_size);
  RtlRegisterGame(Dkc1GameInfo());
  if (!SnesInit(rom, (int)rom_size)) {
    ShowError("Banana Slamma", "The runtime rejected the verified ROM.");
    free(rom);
    SDL_Quit();
    return 4;
  }
  if (!Dkc1SramLoad(&s_sram_store, g_sram, (size_t)g_sram_size,
                    rom_error, sizeof rom_error)) {
    ShowError("Unable to load in-game saves", rom_error);
    free(rom);
    SDL_Quit();
    return 13;
  }

  SavePowerOnState();
  ApplyVoiceVolumes();

  {
    /* Lua mods: <user dir>/mods first, then the examples bundled next to
     * the executable. DKC1_MODS (comma-separated ids) overrides the saved
     * enabled list for one run. */
    static char user_dir[1024], user_mods[1100], bundled[1100];
    const char *override_dir = getenv("DKC1_USER_DIR");
    char *pref = override_dir && *override_dir
                     ? SDL_strdup(override_dir)
                     : SDL_GetPrefPath("Flat2VR", "DKC1Recomp");
    snprintf(user_dir, sizeof user_dir, "%s", pref ? pref : ".");
    SDL_free(pref);
    size_t n = strlen(user_dir);
    if (n > 1 && (user_dir[n - 1] == '/' || user_dir[n - 1] == '\\'))
      user_dir[n - 1] = 0;
    snprintf(user_mods, sizeof user_mods, "%s/mods", user_dir);
#ifdef __ANDROID__
    /* The APK's mods, extracted by DKC1Activity at start. */
    const char *base = Dkc1AndroidBundledDir();
    snprintf(bundled, sizeof bundled, "%smods", base ? base : "./");
#else
    char *base = SDL_GetBasePath();
    snprintf(bundled, sizeof bundled, "%smods", base ? base : "./");
    SDL_free(base);
#endif
    Dkc1ModsConfig mods = {0};
    mods.mod_dirs[0] = user_mods;
    mods.mod_dirs[1] = bundled;
    mods.mod_dir_count = 2;
    mods.user_dir = user_dir;
    const char *enable = getenv("DKC1_MODS");
    mods.enable_override = enable && *enable ? enable : NULL;
    mods.rom = rom;
    mods.rom_size = rom_size;
    mods.open_folder = OpenFolder;
    mods.key_scancode = ModKeyScancode;
    mods.rumble = ModRumble;
    mods.watch_files = true;
    BuildSettingItems();
    mods.settings = &s_host_settings;
    mods.quit = QuitFromMenu;
    mods.reset_game = ResetFromMenu;
    /* The DK64 ROM for the menu textures: next to the DKC ROM, in the user
     * folder or next to the executable. */
    static char rom_dir[PATH_MAX], base_dir[1100];
    snprintf(rom_dir, sizeof rom_dir, "%s", rom_path);
    char *slash = strrchr(rom_dir, '/');
#ifdef _WIN32
    char *backslash = strrchr(rom_dir, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    if (slash) *slash = 0;
    else snprintf(rom_dir, sizeof rom_dir, ".");
    char *exe_dir = SDL_GetBasePath();
    snprintf(base_dir, sizeof base_dir, "%s", exe_dir ? exe_dir : ".");
    SDL_free(exe_dir);
    mods.dk64_dirs[0] = rom_dir;
    mods.dk64_dirs[1] = user_dir;
    mods.dk64_dirs[2] = base_dir;
    mods.dk64_dir_count = 3;
/* Phones cannot start copies of the app: no AI players there. */
#if defined(DKC1_HAVE_LUA) && !defined(DKC1_MOBILE)
    Dkc1BotsSetRom(rom_path);
    mods.bots = Dkc1BotsSet;
#endif
    Dkc1ModsInit(&mods);
    Dkc1AchievementsInit(user_dir);
  }

  /* Baby Kong was removed from the Mods menu (Dixie Kong Country is the only
   * character option now); its persisted state is intentionally ignored so
   * old settings cannot silently reactivate it. */

  const char *snapshot = getenv("DKC1_SAVESTATE_INPUT");
  if (snapshot && *snapshot && !RtlLoadSnapshot(snapshot)) {
    ShowError("Banana Slamma", "Unable to load DKC1_SAVESTATE_INPUT.");
    free(rom);
    SDL_Quit();
    return 20;
  }
  const char *import = getenv("DKC1_SUPERZSNES_STATE");
  if (import && *import) {
    char error[256];
    if ((snapshot && *snapshot) ||
        !Dkc1ImportSuperZsnesState(import, error, sizeof error)) {
      ShowError("Banana Slamma", error);
      free(rom);
      SDL_Quit();
      return 20;
    }
  }

  {
    char startup_error[256];
    if (!RunStartupScript(startup_error, sizeof startup_error)) {
      ShowError("Banana Slamma Playtest", startup_error);
      free(rom);
      SDL_Quit();
      return 21;
    }
  }

  s_paused = EnvironmentEnabled("DKC1_START_PAUSED");
  s_fullscreen_scaling = Dkc1MacSavedFullscreenScaling();
#ifdef _WIN32
  s_haptics_enabled = Dkc1WindowsSavedHaptics();
#endif
  if (getenv("DKC1_HAPTICS"))
    s_haptics_enabled = EnvironmentEnabled("DKC1_HAPTICS");
  if (!HapticWorkerStart()) {
    fprintf(stderr, "warning: haptic worker unavailable: %s\n",
            SDL_GetError());
    s_haptics_enabled = 0;
  }
  Dkc1Msu1Reset(s_msu1);
  ObserveMsu1MusicState();
  {
    const char *smoke = getenv("DKC1_SMOKE_TEST_FRAMES");
    if (smoke && *smoke) {
      char *end = NULL;
      long frames = strtol(smoke, &end, 10);
      if (end && !*end && frames > 0)
        s_smoke_test_frames = frames;
    }
    const char *menu_keys = getenv("DKC1_MODS_MENU");
    if (menu_keys && *menu_keys) {
      const char *at = getenv("DKC1_MODS_MENU_FRAME");
      s_menu_test_frame = at && *at ? atol(at) : 1;
      if (s_menu_test_frame < 1) s_menu_test_frame = 1;
    }
    const char *console = getenv("DKC1_MODS_CONSOLE");
    if (console && *console) {
      const char *at = getenv("DKC1_MODS_CONSOLE_FRAME");
      s_console_test_frame = at && *at ? atol(at) : 1;
      if (s_console_test_frame < 1) s_console_test_frame = 1;
    }
  }
  s_width = Dkc1VideoWidth();
  Dkc1BeginDrawing(s_pixels, (size_t)s_width * 4);
  if (s_paused)
    Dkc1DrawPpuFrame();
  if (!InitVideo()) {
    ShowError("Banana Slamma", SDL_GetError());
    Cleanup(rom);
    return 3;
  }
  Dkc1MacLoadControls(&s_controls);
  Dkc1MacInstallMenu();
#ifdef _WIN32
  /* Attaching the menu bar takes its height from the client area SDL just
   * created; restore the integer-scaled client size beneath it. */
  ApplyWindowedSize();
#endif
  InitAudio();
  OpenFirstController();
  if (LauncherWanted()) {
    Dkc1ModMenuOpenLauncher();
    if (Dkc1ModMenuIsOpen() && s_audio_device) SDL_PauseAudioDevice(s_audio_device, 1);
    /* The real game, hidden, as the backdrop (DKC1_TITLE_SCENE=0: none). */
    const char *scene = getenv("DKC1_TITLE_SCENE");
    if (Dkc1ModMenuIsOpen() && !(scene && scene[0] == '0'))
      Dkc1TitleSceneStart((unsigned)time(NULL) ^ (unsigned)SDL_GetPerformanceCounter());
    /* Tests: with DKC1_LAUNCHER=1 the DKC1_MODS_MENU keys drive the start
     * menu itself, since no game frame runs while it is open. */
    if (Dkc1ModMenuIsLauncher() && s_menu_test_frame == 1) {
      RunMenuTestKeys();
      s_menu_test_frame = 0;
      if (!Dkc1ModMenuIsOpen()) {
        StopTitleScene();
        OverlayMenuClosed();
      }
    }
  }

  char error[256];
  {
    const char *playback_path = getenv("SNESRECOMP_INPUT_PLAY");
    if (playback_path && *playback_path &&
        !Dkc1InputPlaybackLoad(playback_path, &s_input_playback,
                               error, sizeof error)) {
      ShowError("Input playback failed", error);
      Cleanup(rom);
      return 20;
    }
  }
  if (Dkc1WramDumpOpenFromEnvironment(&s_wram_dump,
                                      error, sizeof error) < 0) {
    ShowError("WRAM dump setup failed", error);
    Cleanup(rom);
    return 20;
  }
  Dkc1FlightRecorderSetBuildInfo(
      DKC1_BUILD_COMMIT " " DKC1_BUILD_CONFIG);
  if (Dkc1FlightRecorderInitialize(error, sizeof error) < 0) {
    ShowError("Flight recorder setup failed", error);
    Cleanup(rom);
    return 20;
  }

  const char *assist_test = getenv("DKC1_ASSIST_TEST_INPUT");
  if (assist_test && *assist_test) {
    if (!Dkc1InputPlaybackLoad(assist_test, &s_assist_test_input, error, sizeof error)) {
      ShowError("Assist test input failed", error); Cleanup(rom); return 20;
    }
    s_controls.assist_enabled = 1;
    const char *log = getenv("DKC1_ASSIST_TEST_LOG");
    if (log && *log) s_assist_test_log = fopen(log, "w");
  }
  const char *haptics_status =
      s_haptics_enabled ? "controller stomp haptics on" : "haptics off";
  if (s_msu1 && Dkc1Msu1CurrentTrack(s_msu1))
    snprintf(s_status, sizeof s_status, "MSU-1 track %u | %s",
             Dkc1Msu1CurrentTrack(s_msu1), haptics_status);
  else if (s_msu1)
    snprintf(s_status, sizeof s_status, "MSU-1 waiting for music cue | %s",
             haptics_status);
  else
    snprintf(s_status, sizeof s_status, "Z/X/S/A controls | %s",
             haptics_status);
  if (EnvironmentEnabled("DKC1_START_FULLSCREEN") || s_graphics.fullscreen)
    SetFullscreen(1);
  UpdateTitle();
  InitDisplayLink();
  ApplyPresentationGeometry();
  Present();

  Dkc1FramePacer pacer;
  Dkc1DisplayPacer display_pacer;
  Dkc1PacingLog pacing_log;
  FramePacerInit(&pacer);
  DisplayPacerInit(&display_pacer);
  PacingLogInit(&pacing_log);

  while (s_running) {
    if (s_reset_requested) {
      s_reset_requested = 0;
      ResetGameNow();
    }
    if (s_paused && !s_step_once) {
      PollEvents();
      if (!s_running)
        break;
      if (s_paused && !s_step_once) {
        Dkc1AchievementsIdle();
        s_reanchor_pacer = 1;
        Present();
        SDL_Delay(16);
        continue;
      }
    }

    const int single_step = s_paused && s_step_once;
    const double cadence_wait_start = FramePacerNow();
    pacing_log.target = 0.0;
    if (single_step && s_reanchor_pacer) {
      FramePacerReanchor(&pacer, FramePacerNow());
      s_reanchor_pacer = 0;
    }
    int display_frame_sync = 0;
    if (!single_step) {
      if (s_reanchor_pacer) {
        FramePacerReanchor(&pacer, FramePacerNow());
        s_reanchor_pacer = 0;
      }
      if (s_display_link_active) {
        if (!DisplayPacerWaitForTarget(&pacer, &display_pacer)) {
          PollEvents();
          s_reanchor_pacer = 1;
          continue;
        }
        pacing_log.target = pacer.next_deadline;
        display_frame_sync = 1;
      } else {
        FramePacerWaitForWorkWindow(&pacer);
        pacing_log.target = pacer.next_deadline;
      }
    }
    pacing_log.wait_ms =
        (FramePacerNow() - cadence_wait_start) * 1000.0 / pacer.frequency;

    const double work_start = FramePacerNow();
    double phase_start = work_start;
    Dkc1FrameWorkProfile work_profile = {0};
    /* Pump after the cadence wait so keyboard/controller state is sampled
     * near the display link's target presentation timestamp. */
    PollEvents();
    double phase_end = FramePacerNow();
    work_profile.events = phase_end - phase_start;
    if (!s_running)
      break;
    if (Dkc1ModMenuIsOpen()) {
      /* The game waits while the overlay menu is open; keep presenting so
       * the menu redraws. Under the start menu the title scene runs. */
      const bool scene_live = Dkc1ModMenuIsLauncher() &&
          Dkc1TitleSceneActive() && Dkc1TitleSceneStep(400);
      if (scene_live) {
        Dkc1DrawPpuFrame();
        Dkc1ModMenuSetLauncherLive(true);
        Dkc1ModsDrawOverlay();
      } else {
        Dkc1ModsRedrawOverlay();
      }
      SceneAudio(scene_live);
      /* Tests: DKC1_MODS_MENU_FRAME counts loop ticks in the start menu. */
      if (Dkc1ModMenuIsLauncher() && s_menu_test_frame > 1 &&
          s_loop_tick + 1 == s_menu_test_frame) {
        RunMenuTestKeys();
        s_menu_test_frame = 0;
        if (!Dkc1ModMenuIsOpen()) {
          StopTitleScene();
          OverlayMenuClosed();
        }
      }
      Dkc1AchievementsIdle();
      s_loop_tick++;
      CaptureTestFrame();
      Present();
      if (scene_live) {
        /* The shown scene keeps the game's own cadence: the next deadline
         * is one frame after this one, as after a game frame. Re-anchoring
         * every tick made the wait at the top of the loop start from now,
         * so a tick lasted a frame plus the menu's work (17.7 ms measured):
         * the scene ran some 6% slow and made less audio than the device
         * played. */
        if (!display_frame_sync)
          FramePacerAdvance(&pacer, FramePacerNow(), 0);
      } else {
        SDL_Delay(16);
        s_reanchor_pacer = 1;
      }
      continue;
    }
    if (s_paused && !s_step_once) {
      s_reanchor_pacer = 1;
      continue;
    }
    if (!single_step && s_reanchor_pacer) {
      if (display_frame_sync) {
        pacer.previous_present = 0.0;
        pacer.title_window_start = 0.0;
        pacer.title_window_intervals = 0;
      } else {
        FramePacerReanchor(&pacer, FramePacerNow());
      }
      s_reanchor_pacer = 0;
    }
    phase_start = phase_end;
    uint32_t live_input = PollInput();
    if (s_assist_test_input.count)
      s_host_actions = Dkc1InputPlaybackFrame(&s_assist_test_input,
                                              (size_t)s_assist_test_tick);
    s_assist_test_tick++;
    uint32_t pressed_actions = s_host_actions & ~s_previous_host_actions;
    s_previous_host_actions = s_host_actions;
    if (pressed_actions & kDkc1HostSaveState) QuickSave();
    if (pressed_actions & kDkc1HostLoadState) QuickLoad();
    int fast = !single_step && (s_host_actions & kDkc1HostFastForward) &&
               !(s_host_actions & kDkc1HostRewind);
    if (fast != s_fast_forward) {
      s_fast_forward = fast;
      ResetAudioTimeline();
    }
    if (!single_step && (s_host_actions & kDkc1HostRewind)) {
      if (!s_rewinding) ReconcileHostTimeline();
      s_rewinding = 1;
      RewindOneStep();
      Present();
      FramePacerWaitUntil(pacer.next_deadline, pacer.frequency);
      FramePacerAdvance(&pacer, FramePacerNow(), 0);
      if (s_assist_test_log) fprintf(s_assist_test_log,
          "%ld rewind host=%ld guest=%u pops=%lu history=%zu\n",
          s_assist_test_tick, s_host_frame, snes_frame_counter,
          s_rewind_pops, s_rewind.count);
      continue;
    }
    if (s_rewinding) {
      s_rewinding = 0;
      ReconcileHostTimeline();
      ReanchorRecorder();
      Dkc1AchievementsStateLoaded();
    }
    for (int subframe = 0; subframe < (s_fast_forward ? 3 : 1); subframe++) {
    CaptureRewind();
    uint32_t input = s_input_playback.count
        ? Dkc1InputPlaybackFrame(&s_input_playback, (size_t)s_host_frame)
        : live_input;
    Dkc1ModsBeforeFrame(&input);
    Dkc1DebugRecordInput(input);
    phase_end = FramePacerNow();
    work_profile.input = phase_end - phase_start;
    phase_start = phase_end;
    Dkc1StompProbeCapture(&s_stomp_probe, g_ram);
    RtlRunFrame(input);
    Dkc1ModsAfterFrame();
    Dkc1AchievementsFrame();
    if (s_console_test_frame && s_host_frame + 1 == s_console_test_frame)
      RunConsoleTestCommands();
    if (s_menu_test_frame && s_host_frame + 1 == s_menu_test_frame) {
      RunMenuTestKeys();
      SyncTextInput();
    }
    if (Dkc1StompProbeAccepted(&s_stomp_probe, g_ram))
      PulseStompHaptic();
    ObserveMsu1MusicState();
    phase_end = FramePacerNow();
    work_profile.emulation += phase_end - phase_start;
    if (g_fail || !Dkc1LastLleResult()) {
      char message[160];
      if (g_fail) {
        snprintf(message, sizeof message,
                 "Runtime failure (off-rails execution).");
      } else {
        snprintf(message, sizeof message, "Execution stopped at $%06x.",
                 (unsigned)Dkc1ResumePc());
      }
      ShowError("Banana Slamma stopped", message);
      s_running = 0;
      break;
    }
    if (!Dkc1SramFlush(&s_sram_store, g_sram, (size_t)g_sram_size,
                       false, error, sizeof error) && !s_sram_error_reported) {
      s_sram_error_reported = 1;
      s_paused = 1;
      ShowError("Unable to write in-game saves", error);
    }
    phase_start = phase_end;
    Dkc1DrawPpuFrame();
    phase_end = FramePacerNow();
    work_profile.ppu += phase_end - phase_start;
    phase_start = phase_end;
    s_host_frame++;
    Dkc1BlankScanFrame(s_host_frame, s_pixels, s_width,
                       kDkc1VideoHeight, Dkc1VideoTerrainReady());
    Dkc1InvariantMonitorFrame(s_host_frame);
    if (!Dkc1WramDumpFrame(&s_wram_dump, s_host_frame,
                           snes_frame_counter, g_ram,
                           error, sizeof error)) {
      snprintf(s_status, sizeof s_status, "WRAM dump failed: %.180s", error);
      s_paused = 1;
    }
    Dkc1DebugDumpFrame((int)s_host_frame);
    Dkc1FlightRecorderRecord(s_host_frame, input);
    phase_end = FramePacerNow();
    work_profile.diagnostics += phase_end - phase_start;
    phase_start = phase_end;
    PumpAudio();
    phase_end = FramePacerNow();
    work_profile.audio += phase_end - phase_start;
    } /* canonical subframes; only the completed endpoint is submitted */
    if (!s_running) break;
    if (s_assist_test_log) fprintf(s_assist_test_log,
        "%ld forward host=%ld guest=%u fast=%d history=%zu\n",
        s_assist_test_tick, s_host_frame, snes_frame_counter,
        s_fast_forward, s_rewind.count);
    phase_start = FramePacerNow();
    if (EnvironmentEnabled("DKC1_LIVE_TITLE") &&
        (s_host_frame % 60) == 0)
      UpdateWindowTitle();
    phase_end = FramePacerNow();
    work_profile.title = phase_end - phase_start;
    phase_start = phase_end;
    Dkc1ModsDrawOverlay();
    s_loop_tick++;
    CaptureTestFrame();
    /* Upload and encode while the target still has several milliseconds of
     * lead. Only the lightweight drawable submission remains after the final
     * display-link wait. */
    PreparePresentation();
    phase_end = FramePacerNow();
    work_profile.ppu += phase_end - phase_start;
    const double work_end = FramePacerNow();
    FramePacerRecordWork(&pacer, work_end - work_start);
    FramePacerRecordWorkProfile(&pacer, &work_profile,
                                work_end - work_start);
    pacing_log.setup_ms =
        (work_profile.events + work_profile.input) * 1000.0 / pacer.frequency;
    pacing_log.emulation_ms =
        work_profile.emulation * 1000.0 / pacer.frequency;
    pacing_log.render_ms = work_profile.ppu * 1000.0 / pacer.frequency;
    pacing_log.diagnostics_ms =
        work_profile.diagnostics * 1000.0 / pacer.frequency;
    pacing_log.audio_ms = work_profile.audio * 1000.0 / pacer.frequency;
    PacingLogInjectTestStall(&pacing_log, s_host_frame);

    /* CADisplayLink wakes one interval before a concrete targetTimestamp.
     * Texture upload and command encoding are already complete. Submit the
     * prepared drawable at a four-millisecond lead so compositor pickup
     * variance cannot move ordinary frames between adjacent refresh slots. */
    if (!single_step) {
      if (display_frame_sync &&
          FramePacerNow() > pacer.next_deadline -
              pacer.frequency * kMacSubmitLeadSeconds) {
        if (!DisplayPacerWaitForTarget(&pacer, &display_pacer)) {
          PollEvents();
          s_reanchor_pacer = 1;
          continue;
        }
        pacing_log.target = pacer.next_deadline;
      }
      const double final_wait_start = FramePacerNow();
      FramePacerWaitUntil(
          pacer.next_deadline - pacer.frequency * kMacSubmitLeadSeconds,
          pacer.frequency);
      pacing_log.wait_ms +=
          (FramePacerNow() - final_wait_start) * 1000.0 / pacer.frequency;
    }
    const double present_start = FramePacerNow();
    SubmitPresentation();
    const double presented_at = FramePacerNow();
    FramePacerRecordPresentWait(&pacer, presented_at - present_start);
    FramePacerRecordPresent(&pacer, presented_at);
    PacingLogPresented(&pacing_log, &pacer, &display_pacer,
                       work_start, work_end, present_start, presented_at);
    if (single_step) {
      s_reanchor_pacer = 1;
    } else if (display_frame_sync) {
      s_reanchor_pacer = s_paused ? 1 : 0;
    } else {
      FramePacerAdvance(&pacer, presented_at,
                        s_reanchor_pacer || s_paused);
      s_reanchor_pacer = s_paused ? 1 : 0;
    }
    const char *pause_after = getenv("DKC1_PAUSE_AFTER_FRAME");
    if (pause_after && s_host_frame == strtol(pause_after, NULL, 10)) {
      s_paused = 1;
      s_step_once = 0;
      Dkc1InputPlaybackFree(&s_input_playback);
      Dkc1InputPlaybackFree(&s_assist_test_input);
      s_host_actions = s_previous_host_actions = 0;
      StopControllerRumble();
      ResetAudioTimeline();
      UpdateTitle();
    }
    if (s_smoke_test_frames > 0 && s_host_frame >= s_smoke_test_frames) {
      snprintf(s_status, sizeof s_status,
               "smoke test complete at frame %ld", s_host_frame);
      fprintf(stderr,"[smoke] complete host_frame=%ld\n",s_host_frame);
      UpdateTitle();
      s_running = 0;
    }
    s_step_once = 0;
  }

  /* Quit from the start menu: put the power-on state (and its SRAM) back
   * before anything is saved. */
  StopTitleScene();
  const char *final_state = getenv("DKC1_SAVESTATE_OUTPUT");
  if (final_state && *final_state && !RtlSaveSnapshot(final_state))
    fprintf(stderr, "final snapshot failed: %s\n", final_state);
  FramePacerPrintStats(&pacer);
  DisplayPacerPrintStats(&display_pacer);
  PacingLogClose(&pacing_log);
  char save_error[256];
  /* A failed emulation frame may contain partial cartridge writes. The last
   * successful frame was already flushed; never persist off-rails memory. */
  bool saved = g_fail || !Dkc1LastLleResult() ||
      Dkc1SramFlush(&s_sram_store, g_sram, (size_t)g_sram_size,
                    true, save_error, sizeof save_error);
  if (!saved) ShowError("Unable to write in-game saves", save_error);
  Cleanup(rom);
  return saved ? 0 : 13;
}
