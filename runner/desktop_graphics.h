#ifndef DKC1_DESKTOP_GRAPHICS_H
#define DKC1_DESKTOP_GRAPHICS_H
#include "desktop_crt.h"

enum { kDkc1UpscalerNearest, kDkc1UpscalerBilinear,
       kDkc1UpscalerReconstruct, kDkc1UpscalerSharpBilinear };
/* Graphics API for the window (applied at the next launch). Auto is the
 * OpenGL 3.3 presenter where there is one (every filter), then SDL's own
 * renderers; the others pick one. Only the OpenGL 3.3 and Metal presenters
 * draw the CRT and reconstruct filters. Stored by number: keep the order. */
enum { kDkc1ApiAuto, kDkc1ApiOpenGl33, kDkc1ApiDirect3D11, kDkc1ApiDirect3D12,
       kDkc1ApiDirect3D9, kDkc1ApiOpenGl21, kDkc1ApiOpenGles2, kDkc1ApiMetal,
       kDkc1ApiSoftware, kDkc1ApiCount };
typedef struct Dkc1GraphicsSettings {
  int display, upscaler, screen;
  int reconstruct_mode, strength, softness, shading;
  Dkc1CrtSettings crt;
  int window_scale, fullscreen, aspect, edge;
  int audio_enabled, volume, state_slot;
  int aquatic_fixes;
  int launcher;            /* start menu at launch */
  /* Partner poses; off, as in the cartridge. Its own name so that the "on"
   * older versions saved for everybody is not read back. */
  int partner_celebration_optin;
  int graphics_api;                  /* kDkc1Api* */
  int music_volume, sfx_volume;      /* 0..100, applied on top of volume */
  int messages;                      /* 0 normal, 1 compact, 2 hidden */
  int touch_controls, touch_opacity; /* kDkc1Touch* (Auto/On/Off); 20..100 */
} Dkc1GraphicsSettings;
void Dkc1GraphicsDefault(Dkc1GraphicsSettings *s);
void Dkc1GraphicsClamp(Dkc1GraphicsSettings *s);
#endif
