#ifndef _ROLLER_MENU_ART_H
#define _ROLLER_MENU_ART_H

#include "types.h"

/* FAT3D: "Sharp menu pictures". When the GPU menu renderer loads a 1995
 * front-end picture it asks for a sharp version, made from the player's own
 * copy:
 *   - the purple background is smoothed (no colour steps or dither stripes)
 *     and scaled up 4x, the black panel's edges kept straight;
 *   - the round icons and cup badges are scaled up with crisp, smooth edges;
 *   - the painted words (headings, buttons, track and car names) are drawn
 *     from sharp letters baked by tools/make_menu_art.py (menu_art_hd.h), in
 *     the 1995 word's colours and glow.
 * Pictures are recognised by a fingerprint of their pixels; anything else
 * (other data, mods) keeps the 1995 look.
 *
 * Returns RGBA pixels (free() them) and their size, or NULL if the picture
 * isn't one of these. pixels: the 8-bit picture, w x h; pal: its palette. */
uint8 *menu_art_make(const uint8 *pixels, int w, int h, const tColor *pal, int *pOutW, int *pOutH);

/* Any whole-screen picture, smoothed without blurring its edges (the dither
 * and colour steps go, outlines stay), scaled up by scale; for pictures that
 * aren't recognised, such as the championship winner's animation frames. */
uint8 *menu_art_make_picture(const uint8 *pixels, int w, int h, const tColor *pal, int scale,
                             int *pOutW, int *pOutH);

#endif
