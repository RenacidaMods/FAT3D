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
  PICTURE_TEXT_TITLE = 2  /* a painted title (tabtext.bm): ch '0' + block, the box its letters */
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

/* Called by front_text. True if it drew the line (the modern letters listed,
 * the rest drawn into the picture), false to draw it the 1995 way. */
bool picture_text_capture(tBlockHeader *pFont, const char *szText,
                          const char *mappingTable, int *pCharVOffsets,
                          int iX, int iY, uint8 byColour, int iAlignment);

#endif
