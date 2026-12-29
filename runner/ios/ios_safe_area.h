#ifndef DKC1_IOS_SAFE_AREA_H
#define DKC1_IOS_SAFE_AREA_H

#ifdef __cplusplus
extern "C" {
#endif

struct SDL_Window;

/* The window's safe-area insets (rounded corners, camera housing, home
 * indicator) in points: left, top, right, bottom. Returns 0 when unknown. */
int Dkc1IosSafeAreaInsets(struct SDL_Window *window, float out[4]);

#ifdef __cplusplus
}
#endif

#endif
