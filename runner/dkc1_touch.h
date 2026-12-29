#ifndef DKC1_TOUCH_H
#define DKC1_TOUCH_H
/* SNES-style touch controls for the SDL hosts (and an Android build).
 *
 * The layout, the finger tracking and the button state are plain C with no
 * SDL: the host passes finger events in output pixels and reads back the
 * SNES buttons (B=1 Y=2 Select=4 Start=8 Up=0x10 Down=0x20 Left=0x40
 * Right=0x80 A=0x100 X=0x200 L=0x400 R=0x800) and the quads to draw.
 *
 * Behaviour follows the iOS controls (runner/ios/ios_touch_button.c): every
 * finger keeps the control it started on, the cross slides between
 * directions and diagonals, a thumb that starts on Y and rolls onto B
 * presses both (run + jump), and two quick taps on Y hold it until the next
 * two taps. The pictures are cut from PocketArch's SNES overlay
 * (tools/build_touch_art.py, dkc1_touch_art.c). */
#include <stdbool.h>
#include <stdint.h>

enum { kDkc1TouchAuto, kDkc1TouchOn, kDkc1TouchOff };

/* Pictures (see dkc1_touch_art_data.h for the order), then a plain white
 * disc made at run time that shades a pressed face button. */
enum { kDkc1TouchImageDpad, kDkc1TouchImageButtons, kDkc1TouchImageL,
       kDkc1TouchImageR, kDkc1TouchImageSelect, kDkc1TouchImageStart,
       kDkc1TouchImageMenu, kDkc1TouchImageDisc, kDkc1TouchImageCount };

/* One textured rectangle: output pixels (top-left origin), texture
 * coordinates (0..1), a colour multiplier (pressed parts are darker, a held
 * Y greener) and an opacity. Draw them in order, blended over the frame. */
typedef struct Dkc1TouchQuad {
  int image;
  float x0, y0, x1, y1;
  float u0, v0, u1, v1;
  float r, g, b, alpha;
} Dkc1TouchQuad;
enum { kDkc1TouchMaxQuads = 24 };

/* Settings: Auto shows the controls once the screen is touched and hides
 * them when a controller or the keyboard plays; On always; Off never. */
void Dkc1TouchSetMode(int mode);
void Dkc1TouchSetOpacity(int percent); /* 20..100 */
/* The drawing surface in pixels; call when it changes (cheap otherwise). */
void Dkc1TouchSetLayout(int width, int height);
/* Edges of the surface the controls keep clear, in the same pixels as
 * Dkc1TouchSetLayout (the iOS safe area); zero by default. */
void Dkc1TouchSetInsets(int left, int top, int right, int bottom);

/* Finger events in output pixels; time in seconds. */
void Dkc1TouchFingerDown(int64_t finger, float x, float y, double time);
void Dkc1TouchFingerMove(int64_t finger, float x, float y, double time);
void Dkc1TouchFingerUp(int64_t finger, float x, float y, double time);
/* Releases everything (focus lost, menu opened, app paused). */
void Dkc1TouchCancel(void);
/* Releases taps that were lifted sooner than the minimum press time; call
 * every loop with the clock the finger times use (seconds). */
void Dkc1TouchUpdate(double now);
/* A controller button or a game key was used (Auto hides the controls). */
void Dkc1TouchOtherInput(void);

bool Dkc1TouchVisible(void);
/* Auto mode: show the pad now, as after a touch (phones start with it). */
void Dkc1TouchShow(void);
uint32_t Dkc1TouchButtons(void);
/* True once for every tap on MENU. */
bool Dkc1TouchTakeMenu(void);
/* True while Y is held by a double tap. */
bool Dkc1TouchYLatched(void);
int Dkc1TouchQuads(Dkc1TouchQuad *out, int max);

/* A picture as straight-alpha 0xAARRGGBB pixels, decoded on first use;
 * NULL if it cannot be decoded. Implemented in dkc1_touch_art.c. */
typedef struct Dkc1TouchImage { const uint32_t *px; int w, h; } Dkc1TouchImage;
const Dkc1TouchImage *Dkc1TouchImageGet(int image);
#endif
