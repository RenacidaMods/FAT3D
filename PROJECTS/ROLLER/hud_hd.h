#ifndef _ROLLER_HUD_HD_H
#define _ROLLER_HUD_HD_H

/* FAT3D: the modern race HUD (with the "Modern menu font" setting, GPU
 * renderer only).
 *
 * The race HUD is drawn by the 1995 code into an 8-bit 640x400-style layer
 * that the GPU lays over the scene. While a frame's HUD is drawn, the
 * routines that put the panel pictures (POS, LAP, the digits, mph, GEAR, the
 * gear number) and the HUD letters (tiny, small and zooming text) into that
 * layer ask hud_hd first: if it takes a glyph, it lists it here and the 1995
 * pixels are left out (or, for the tiny text, only its black cell is drawn).
 * The scene renderer then draws each listed glyph sharp, from a baked atlas
 * (tools/make_hud_font.py), stretched to the 1995 glyph's own ink box,
 * through the same transform as the HUD layer (HUD scale, widescreen). */

#include "types.h"
#include "func3.h" /* tBlockHeader */
#include <stdbool.h>

enum {
  HUD_HD_LAYER_MAIN = 0,    /* the HUD itself (scaled by HUD scale) */
  HUD_HD_LAYER_MESSAGE = 1  /* zoom messages and the pause menus (never scaled) */
};

#define HUD_HD_NO_TINT 0xFFFF

typedef struct {
  float x0, y0, x1, y1;     /* HUD pixels: the box the glyph fills */
  short nGlyph;             /* index into hud_font_hd_glyphs */
  unsigned short uiTint;    /* palette index of the tint, or HUD_HD_NO_TINT */
  uint8 byLayer;            /* HUD_HD_LAYER_* */
  uint8 byFaceFit;          /* 1: the box is the 1995 letter's face; the outline goes round it */
  float fOutline;           /* >0: black outline drawn this many HUD pixels round it */
} HudHDItem;

/* Frame lifetime (game_render.c): begin clears the list; active says whether
 * this frame's HUD is modern (GPU renderer, setting on, atlas loaded). */
void hud_hd_frame_begin(bool bActive);
bool hud_hd_active(void);
void hud_hd_set_layer(int iLayer);
int hud_hd_count(void);
const HudHDItem *hud_hd_items(void);
/* HUD pixels covered by listed glyphs (1 byte each, stride winw), so HUD
 * scale still finds the HUD pieces whose 1995 pixels were left out. */
const uint8 *hud_hd_coverage(int *piW, int *piH);

/* Hooks. Each returns true if it took the glyph: the caller then skips its
 * own drawing (but still advances its position). */

/* A HUD font letter: sheet is rev_vga[0] (tiny), [1] (small) or [3] (zoom);
 * its block idx lands with its top-left at (iX, iY), sx by sy HUD pixels per
 * glyph pixel; byTint is the colour its white face is drawn in (0x8F unless
 * the game recolours it). */
bool hud_hd_text(tBlockHeader *pSheet, int iIdx, char ch, int iX, int iY,
                 float fSX, float fSY, uint8 byTint);
/* A panel picture (rev_vga[2] block idx) printed at pDest, scr_size scaled. */
bool hud_hd_panel(int iIdx, uint8 *pDest);
/* A rev_vga[4] picture printed at pDest, scr_size scaled: takes the kill
 * skull (block 8) and draws the modern skull instead. */
bool hud_hd_icon(int iIdx, uint8 *pDest);
/* The rev dial (rev_vga[2] block 0) printed at pDest: lists GEAR and returns
 * a mask (one byte per dial pixel: 0 = draw as usual, else the colour to draw
 * instead, the band's black under GEAR), or NULL. */
const uint8 *hud_hd_dial(uint8 *pDest, tBlockHeader *pDial);

/* Implemented by the GPU scene renderer (scene_render_gpu.c): the glyph
 * index for code in set, or -1. */
int scene_render_gpu_hud_glyph(int iSet, char code);

#endif
