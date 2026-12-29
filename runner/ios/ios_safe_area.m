/* Safe-area insets of the SDL window's UIKit view (SDL2 has no API for it). */

#import <UIKit/UIKit.h>

#include <SDL.h>
#include <SDL_syswm.h>

#include "ios_safe_area.h"

int Dkc1IosSafeAreaInsets(struct SDL_Window *window, float out[4]) {
  out[0] = out[1] = out[2] = out[3] = 0;
  SDL_SysWMinfo info;
  SDL_VERSION(&info.version);
  if (!window || !SDL_GetWindowWMInfo(window, &info) ||
      info.subsystem != SDL_SYSWM_UIKIT || !info.info.uikit.window)
    return 0;
  UIWindow *ui = info.info.uikit.window;
  UIEdgeInsets insets = ui.rootViewController.view.safeAreaInsets;
  if (!ui.rootViewController) insets = ui.safeAreaInsets;
  out[0] = (float)insets.left;
  out[1] = (float)insets.top;
  out[2] = (float)insets.right;
  out[3] = (float)insets.bottom;
  return 1;
}
