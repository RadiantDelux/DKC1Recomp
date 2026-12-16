#ifndef DKC1_LINUX_COMPAT_H
#define DKC1_LINUX_COMPAT_H
/* Mach clock shims for the Linux SDL host. CLOCK_MONOTONIC nanoseconds are
 * the tick unit, so the timebase is 1/1 and deadlines stay absolute. */
#include <errno.h>
#include <stdint.h>
#include <time.h>

typedef struct { uint32_t numer, denom; } mach_timebase_info_data_t;

static inline uint64_t mach_absolute_time(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static inline void mach_timebase_info(mach_timebase_info_data_t *info) {
  info->numer = 1;
  info->denom = 1;
}

static inline int mach_wait_until(uint64_t deadline) {
  struct timespec ts;
  ts.tv_sec = (time_t)(deadline / 1000000000ull);
  ts.tv_nsec = (long)(deadline % 1000000000ull);
  while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
  }
  return 0;
}

#endif
