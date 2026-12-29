/* Drives runner/dkc1_touch.c with finger events on a 2400x1080 phone
 * screen and checks the SNES buttons it reports. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "dkc1_touch.h"
#include "dkc1_touch_art_layout.h"

static int s_failures;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);        \
      s_failures++;                                                     \
    }                                                                   \
  } while (0)

enum { W = 2400, H = 1080 };

/* Where things are, from the quads the module draws. */
static Dkc1TouchQuad Full(int image) {
  Dkc1TouchQuad q[kDkc1TouchMaxQuads];
  const int n = Dkc1TouchQuads(q, kDkc1TouchMaxQuads);
  for (int i = 0; i < n; i++)
    if (q[i].image == image && q[i].u0 == 0 && q[i].v0 == 0 && q[i].u1 == 1 && q[i].v1 == 1)
      return q[i];
  fprintf(stderr, "image %d not drawn\n", image);
  exit(1);
}

static void Face(int face, float *x, float *y) {
  const Dkc1TouchQuad b = Full(kDkc1TouchImageButtons);
  *x = b.x0 + kTouchArtFace[face][0] * (b.x1 - b.x0);
  *y = b.y0 + kTouchArtFace[face][1] * (b.y1 - b.y0);
}

static void Centre(int image, float *x, float *y) {
  const Dkc1TouchQuad q = Full(image);
  *x = (q.x0 + q.x1) / 2;
  *y = (q.y0 + q.y1) / 2;
}

int main(void) {
  /* Every embedded picture decodes at the size the layout was built for. */
  for (int i = 0; i < kDkc1TouchImageDisc; i++) {
    const Dkc1TouchImage *im = Dkc1TouchImageGet(i);
    CHECK(im && im->w == kTouchArtSize[i][0] && im->h == kTouchArtSize[i][1]);
  }
  const Dkc1TouchImage *disc = Dkc1TouchImageGet(kDkc1TouchImageDisc);
  CHECK(disc && disc->px[0] >> 24 == 0 && disc->px[64 * disc->w + 64] >> 24 == 255);
  CHECK(Dkc1TouchImageGet(kDkc1TouchImageCount) == NULL);

  Dkc1TouchSetLayout(W, H);
  Dkc1TouchSetMode(kDkc1TouchAuto);
  CHECK(!Dkc1TouchVisible());
  CHECK(Dkc1TouchQuads(NULL, 0) == 0);

  /* Auto: the first touch shows the controls (and still counts). */
  Dkc1TouchFingerDown(99, 5, H / 2.0f, 0.0);
  CHECK(Dkc1TouchVisible());
  CHECK(Dkc1TouchButtons() == 0); /* empty screen area */
  Dkc1TouchFingerUp(99, 5, H / 2.0f, 0.1);

  float x, y, bx, by;
  /* Every face button gives its own bit. */
  const struct { int face; uint32_t bit; } faces[] = {
      {kTouchFaceB, 0x001}, {kTouchFaceY, 0x002}, {kTouchFaceA, 0x100}, {kTouchFaceX, 0x200}};
  for (int i = 0; i < 4; i++) {
    Face(faces[i].face, &x, &y);
    Dkc1TouchFingerDown(1, x, y, 1.0 + i);
    CHECK(Dkc1TouchButtons() == faces[i].bit);
    Dkc1TouchFingerUp(1, x, y, 1.5 + i);
    CHECK(Dkc1TouchButtons() == 0);
  }

  /* Run + jump: one thumb on Y rolls onto B, then back off it. */
  Face(kTouchFaceY, &x, &y);
  Face(kTouchFaceB, &bx, &by);
  Dkc1TouchFingerDown(2, x, y, 10.0);
  CHECK(Dkc1TouchButtons() == 0x002);
  Dkc1TouchFingerMove(2, bx, by, 10.1);
  CHECK(Dkc1TouchButtons() == 0x003);
  Dkc1TouchFingerMove(2, x, y, 10.2);
  CHECK(Dkc1TouchButtons() == 0x002);
  Dkc1TouchFingerUp(2, x, y, 10.3);
  CHECK(Dkc1TouchButtons() == 0);

  /* Y with one finger and B with another, released in any order. */
  Dkc1TouchFingerDown(3, x, y, 11.0);
  Dkc1TouchFingerDown(4, bx, by, 11.1);
  CHECK(Dkc1TouchButtons() == 0x003);
  Dkc1TouchFingerUp(4, bx, by, 11.2);
  CHECK(Dkc1TouchButtons() == 0x002);
  Dkc1TouchFingerUp(3, x, y, 11.3);
  CHECK(Dkc1TouchButtons() == 0);

  /* Two quick taps on Y hold it; two more release it. */
  Dkc1TouchFingerDown(5, x, y, 20.00); Dkc1TouchFingerUp(5, x, y, 20.05);
  Dkc1TouchFingerDown(5, x, y, 20.15); Dkc1TouchFingerUp(5, x, y, 20.20);
  CHECK(Dkc1TouchYLatched());
  CHECK(Dkc1TouchButtons() == 0x002);
  Dkc1TouchFingerDown(6, bx, by, 21.0);
  CHECK(Dkc1TouchButtons() == 0x003); /* jump while running */
  Dkc1TouchFingerUp(6, bx, by, 21.1);
  Dkc1TouchFingerDown(5, x, y, 22.00); Dkc1TouchFingerUp(5, x, y, 22.05);
  Dkc1TouchFingerDown(5, x, y, 22.15); Dkc1TouchFingerUp(5, x, y, 22.20);
  CHECK(!Dkc1TouchYLatched());
  CHECK(Dkc1TouchButtons() == 0);

  /* The cross: directions, diagonals and sliding without lifting. */
  float dx, dy;
  Centre(kDkc1TouchImageDpad, &dx, &dy);
  const Dkc1TouchQuad d = Full(kDkc1TouchImageDpad);
  const float arm = (d.x1 - d.x0) * 0.4f;
  Dkc1TouchFingerDown(7, dx + arm, dy, 30.0);
  CHECK(Dkc1TouchButtons() == 0x80);
  Dkc1TouchFingerMove(7, dx + arm, dy - arm, 30.1);
  CHECK(Dkc1TouchButtons() == (0x80 | 0x10));
  Dkc1TouchFingerMove(7, dx - arm, dy, 30.2);
  CHECK(Dkc1TouchButtons() == 0x40);
  Dkc1TouchFingerMove(7, dx - arm * 3, dy + arm * 3, 30.3); /* off the picture */
  CHECK(Dkc1TouchButtons() == (0x40 | 0x20));
  Dkc1TouchFingerMove(7, dx, dy, 30.4);
  CHECK(Dkc1TouchButtons() == 0);
  /* Cross and a face button at once. */
  Dkc1TouchFingerMove(7, dx + arm, dy, 30.5);
  Face(kTouchFaceB, &bx, &by);
  Dkc1TouchFingerDown(8, bx, by, 30.6);
  CHECK(Dkc1TouchButtons() == (0x80 | 0x001));
  Dkc1TouchFingerUp(7, dx + arm, dy, 30.7);
  Dkc1TouchFingerUp(8, bx, by, 30.8);
  CHECK(Dkc1TouchButtons() == 0);

  /* Shoulders, Select and Start. */
  const struct { int image; uint32_t bit; } smalls[] = {
      {kDkc1TouchImageL, 0x400}, {kDkc1TouchImageR, 0x800},
      {kDkc1TouchImageSelect, 0x004}, {kDkc1TouchImageStart, 0x008}};
  for (int i = 0; i < 4; i++) {
    Centre(smalls[i].image, &x, &y);
    Dkc1TouchFingerDown(9, x, y, 40.0 + i);
    CHECK(Dkc1TouchButtons() == smalls[i].bit);
    Dkc1TouchFingerUp(9, x, y, 40.5 + i);
  }

  /* MENU reports one tap, on release, and presses no game button. */
  Centre(kDkc1TouchImageMenu, &x, &y);
  Dkc1TouchFingerDown(10, x, y, 50.0);
  CHECK(Dkc1TouchButtons() == 0);
  CHECK(!Dkc1TouchTakeMenu());
  Dkc1TouchFingerUp(10, x, y, 50.1);
  CHECK(Dkc1TouchTakeMenu());
  CHECK(!Dkc1TouchTakeMenu());

  /* Pressed parts are drawn again, darker, over their picture. */
  Face(kTouchFaceA, &x, &y);
  const int idle = Dkc1TouchQuads((Dkc1TouchQuad[kDkc1TouchMaxQuads]){0}, kDkc1TouchMaxQuads);
  Dkc1TouchFingerDown(11, x, y, 60.0);
  Dkc1TouchQuad q[kDkc1TouchMaxQuads];
  const int busy = Dkc1TouchQuads(q, kDkc1TouchMaxQuads);
  CHECK(busy == idle + 1);
  CHECK(q[busy - 1].image == kDkc1TouchImageDisc && q[busy - 1].r < 1);

  /* A controller or key hides Auto controls and lets go of everything. */
  Dkc1TouchOtherInput();
  CHECK(!Dkc1TouchVisible());
  CHECK(Dkc1TouchButtons() == 0);
  Dkc1TouchFingerUp(11, x, y, 60.1); /* stale release after the cancel */
  CHECK(Dkc1TouchButtons() == 0);

  /* On: always drawn, never hidden by other input. Off: touches ignored. */
  Dkc1TouchSetMode(kDkc1TouchOn);
  Dkc1TouchOtherInput();
  CHECK(Dkc1TouchVisible());
  Dkc1TouchSetMode(kDkc1TouchOff);
  Dkc1TouchFingerDown(12, x, y, 70.0);
  CHECK(!Dkc1TouchVisible() && Dkc1TouchButtons() == 0);

  /* Portrait layouts keep every control on screen. */
  Dkc1TouchSetMode(kDkc1TouchOn);
  Dkc1TouchSetLayout(1080, 2400);
  const int n = Dkc1TouchQuads(q, kDkc1TouchMaxQuads);
  for (int i = 0; i < n; i++)
    CHECK(q[i].x0 >= 0 && q[i].x1 <= 1080 && q[i].y0 >= 0 && q[i].y1 <= 2400);

  /* Safe-area insets (an iPhone in landscape: 177 px at each side, 63 px
   * at the bottom) keep every control inside the safe rectangle. */
  Dkc1TouchSetInsets(177, 0, 177, 63);
  Dkc1TouchSetLayout(2796, 1290);
  const int m = Dkc1TouchQuads(q, kDkc1TouchMaxQuads);
  CHECK(m > 0);
  for (int i = 0; i < m; i++)
    CHECK(q[i].x0 >= 177 && q[i].x1 <= 2796 - 177 && q[i].y0 >= 0 && q[i].y1 <= 1290 - 63);
  {
    float x, y;
    Centre(kDkc1TouchImageStart, &x, &y);
    Dkc1TouchFingerDown(40, x, y, 200.0);
    CHECK(Dkc1TouchButtons() == 0x008);
    Dkc1TouchFingerUp(40, x, y, 200.1);
  }
  Dkc1TouchSetInsets(0, 0, 0, 0);

  /* A tap shorter than a frame still presses for the minimum time. */
  Dkc1TouchSetLayout(W, H);
  {
    float x, y;
    Centre(kDkc1TouchImageStart, &x, &y);
    Dkc1TouchFingerDown(41, x, y, 300.0);
    Dkc1TouchFingerUp(41, x, y, 300.004);
    CHECK(Dkc1TouchButtons() == 0x008);
    Dkc1TouchUpdate(300.03);
    CHECK(Dkc1TouchButtons() == 0x008);
    Dkc1TouchFingerDown(41, x + 1, y, 300.035); /* the same id, a new finger */
    Dkc1TouchUpdate(300.06);
    CHECK(Dkc1TouchButtons() == 0x008);      /* the second finger holds it */
    Dkc1TouchFingerUp(41, x + 1, y, 300.2);
    CHECK(Dkc1TouchButtons() == 0);
  }

  if (s_failures) return 1;
  puts("touch controls: ok");
  return 0;
}
