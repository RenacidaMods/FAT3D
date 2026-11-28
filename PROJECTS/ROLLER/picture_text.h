#ifndef _ROLLER_PICTURE_TEXT_H
#define _ROLLER_PICTURE_TEXT_H

/* FAT3D: the modern menu font on screens drawn as one 640x400 picture (race
 * results, championship and team tables, lap records, time trials, the race
 * round-up and championship-over messages).
 *
 * While such a screen draws its picture, front_text leaves out the letters
 * the modern font replaces and lists them here instead. The picture is then
 * shown through the GPU menu renderer, with the modern letters drawn sharp on
 * top at the screen's own resolution. Letters the modern font doesn't have
 * (accented letters, symbols) stay in the picture as before.
 *
 * Only while a screen that calls picture_text_begin() is up, the "Modern menu
 * font" setting is on, the GPU menus are in use and the CRT filter is off.
 * Anything else draws exactly as before. */

#include "types.h"
#include "func3.h"
#include <stdbool.h>

enum {
  PICTURE_TEXT_PLAIN = 0, /* font2 (the list font): one letter in its old block */
  PICTURE_TEXT_BOLD = 1,  /* font4 / font5 (big condensed): laid out a whole line at a time */
  PICTURE_TEXT_TITLE = 2, /* a painted title (tabtext.bm): ch '0' + block, the box its letters */
  PICTURE_TEXT_CAR = 3,   /* a small car picture (smallcar.bm): ch = car design, the box the block */
  PICTURE_TEXT_SKULL = 4  /* a skull icon (smallcar.bm block 9): the box the block; tints below */
};

typedef struct {
  char ch;              /* the character; ' ' is a gap in a bold line */
  uint8 byColour;       /* palette index of the text colour */
  uint8 byKind;         /* PICTURE_TEXT_PLAIN or PICTURE_TEXT_BOLD */
  uint8 byAlign;        /* bold lines: 0 left, 1 centre, 2 right */
  short nLine;          /* which line (front_text call) the letter belongs to */
  short nCellX, nCellW; /* the 1995 glyph's block: left edge and width */
  short nInkL, nInkR;   /* its ink columns from nCellX (nInkR < nInkL: none) */
  short nBaseY, nCap;   /* the line's baseline and capital height */
  short nLineX, nLineW; /* bold lines: the x passed to front_text, old width */
  uint8 byTint2, byTint3; /* skulls: palette indexes of the bones and the outline */
} PictureTextGlyph;

void picture_text_begin(void);  /* a picture screen starts drawing its picture */
void picture_text_end(void);    /* the screen has finished */
bool picture_text_screen(void); /* a picture screen is up */
int picture_text_count(void);
const PictureTextGlyph *picture_text_glyphs(void);

/* A painted results title (tabtext.bm block iIdx, 0-4) at (iX, iY): true if
 * it's listed to be drawn in the modern font (the caller then skips the block,
 * so the screen's own background shows behind the new letters). Title boxes:
 * nCellX, nCellW = the letters' left edge and width, nBaseY = their bottom,
 * nCap = their height. */
bool picture_text_title(tBlockHeader *pSheet, int iIdx, int iX, int iY);

/* FAT3D: a small car picture (smallcar.bm block iBlock, of car design
 * iDesign) at (iX, iY): true if it's listed to be drawn as that car's 3D
 * model instead (the caller then skips the block). Designs 0-7 only. Box:
 * nCellX, nBaseY = the block's top left, nCellW, nCap = its size. */
bool picture_text_car(tBlockHeader *pSheet, int iBlock, int iDesign, int iX, int iY);

/* FAT3D: the skull icon (smallcar.bm block 9) at (iX, iY): true if it's
 * listed to be drawn as the modern skull (the caller skips the block). Box as
 * for cars; byColour, byTint2, byTint3 = the 1995 icon's lightest, middle and
 * darkest colours (skull; bones and shading; outline), so it fades with the
 * screen. */
bool picture_text_skull(tBlockHeader *pSheet, int iX, int iY);

/* Called by front_text. True if it drew the line (the modern letters listed,
 * the rest drawn into the picture), false to draw it the 1995 way. */
bool picture_text_capture(tBlockHeader *pFont, const char *szText,
                          const char *mappingTable, int *pCharVOffsets,
                          int iX, int iY, uint8 byColour, int iAlignment);

#endif
