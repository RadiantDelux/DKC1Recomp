#pragma once
/* Free menu art, used when no Donkey Kong 64 ROM is found: the Slamma menu
 * font (from Freckle Face, SIL OFL 1.1) and CC0 wood textures, baked to
 * 16-bit colour by tools/build_menu_art.py into dkc1_menu_art_data.h.
 * Same shapes as the DK64 lookups, so the menus draw either set.
 * DKC1_MENU_ART=0 keeps the plain look. See docs/DK64_MENUS.md. */

#include "dkc1_dk64_assets.h"

/* The texture for a kDk64Tex* id (Wood, Plank, the arrow frames), or NULL
 * when the free set has none or it is turned off. */
const Dkc1Dk64Texture *Dkc1MenuArtGet(int id);
/* The free font's glyph for c (letters in either case), or NULL. */
const Dkc1Dk64Glyph *Dkc1MenuArtGlyph(char c);
void Dkc1MenuArtFree(void);
