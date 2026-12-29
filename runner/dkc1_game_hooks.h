#pragma once
/* What the player screens (dkc1_screens.c) need from the frame being drawn. */

/* When set, called after each scanline is drawn, before the next one reuses
 * the renderer's sprite buffer. */
extern void (*g_dkc1_line_drawn)(int line);

/* Native screen positions of the single bananas drawn this frame. */
int Dkc1GameBananas(int *x, int *y, int max);
