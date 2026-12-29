#ifndef DKC1_WINDOWS_PLATFORM_H
#define DKC1_WINDOWS_PLATFORM_H
#include <SDL.h>
#include "desktop_graphics.h"
#include "dkc1_touch.h"
void Dkc1WindowsAttach(SDL_Window *window);
void Dkc1WindowsEvent(const SDL_Event *event);
void Dkc1WindowsDetach(void);
void Dkc1WindowsShowMenuBar(int visible);
int Dkc1WindowsMenuBarVisible(void);
int Dkc1WindowsSavedHaptics(void);
void Dkc1WindowsSetHaptics(int enabled);
void Dkc1WindowsUpdateHapticsMenu(int enabled);
bool Dkc1WindowsGraphicsInit(SDL_Window *window);
void Dkc1WindowsGraphicsDraw(const uint32_t *pixels,int w,int h,int display_width,
                             const Dkc1GraphicsSettings *settings);
/* Overlay icons drawn after the final pass at window resolution, in frame
 * pixels (see Dkc1OverlaySprite in dkc1_mods.h). Only the flat display uses
 * them; the list is read during the next Dkc1WindowsGraphicsDraw. */
typedef struct {
  const uint32_t *px; /* straight-alpha 0xAARRGGBB, w * h */
  int w, h, x, y, size, clip_y0, clip_y1;
} Dkc1GlSprite;
void Dkc1WindowsGraphicsSetSprites(const Dkc1GlSprite *sprites, int count);
/* Touch controls drawn over everything after the final pass, in every
 * display mode. The quads are in pixels of a width x height surface (the
 * drawable); they are scaled if the output differs. Read during the next
 * Dkc1WindowsGraphicsDraw. */
void Dkc1WindowsGraphicsSetTouch(const Dkc1TouchQuad *quads, int count, int width, int height);
/* Test only: write the next drawn window image to path as binary PPM. */
void Dkc1WindowsGraphicsCaptureNext(const char *path);
/* Strips at the left and right of the window, w by h units (h: its height);
 * the picture is fitted between them. w = 0: none. */
void Dkc1WindowsGraphicsSetSides(const uint32_t *left,const uint32_t *right,int w,int h,
                                 uint32_t color,uint32_t serial);
void Dkc1WindowsGraphicsSwap(void);
void Dkc1WindowsGraphicsClose(void);
int Dkc1WindowsGraphicsTest(void);
int Dkc1WindowsPlatformTest(const char *directory);
#endif
