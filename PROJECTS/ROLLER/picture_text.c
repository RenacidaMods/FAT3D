/* FAT3D: the modern menu font on screens drawn as one 640x400 picture.
 * See picture_text.h. */
#include "picture_text.h"
#include "frontend.h" /* font2_ascii, font4_ascii */
#include "roller.h"   /* g_bModernMenuFont, g_iCRTFilterMode, GetMenuRenderer */
#include "menu_render.h"
#include "3d.h"     /* palette */
#if !defined(IS_WASM)
#include "menu_render_gpu.h"
#endif
#include <string.h>

#define PICTURE_TEXT_MAX 1024

static PictureTextGlyph s_glyphs[PICTURE_TEXT_MAX];
static int s_iCount;
static short s_nLine;
static bool s_bScreen;

void picture_text_begin(void)
{
  s_iCount = 0;
  s_nLine = 0;
  s_bScreen = true;
}

void picture_text_end(void)
{
  /* The small 3D cars hold shared car atlases: let them go with the screen. */
  if (s_bScreen)
    menu_render_free_small_cars(GetMenuRenderer());
  s_iCount = 0;
  s_bScreen = false;
}

bool picture_text_screen(void) { return s_bScreen; }
int picture_text_count(void) { return s_bScreen ? s_iCount : 0; }
const PictureTextGlyph *picture_text_glyphs(void) { return s_glyphs; }

#if defined(IS_WASM)

bool picture_text_title(tBlockHeader *pSheet, int iIdx, int iX, int iY)
{
  (void)pSheet; (void)iIdx; (void)iX; (void)iY;
  return false;
}

bool picture_text_capture(tBlockHeader *pFont, const char *szText,
                          const char *mappingTable, int *pCharVOffsets,
                          int iX, int iY, uint8 byColour, int iAlignment)
{
  (void)pFont; (void)szText; (void)mappingTable; (void)pCharVOffsets;
  (void)iX; (void)iY; (void)byColour; (void)iAlignment;
  return false;
}

#else

/* The colour a bold (font4 / font5) glyph shows: the text colour if it has
 * any tinted pixels (0x8F), else its own main colour (these fonts are mostly
 * drawn in their own colours). The plain font always takes the text colour,
 * as in the GPU menus. */
static uint8 BlockColour(tBlockHeader *pFont, int iIdx, uint8 byTint)
{
  const tBlockHeader *pBlock = &pFont[iIdx];
  const uint8 *pPx = (const uint8 *)pFont + pBlock->iDataOffset;
  int aiCount[256] = {0};
  int iBest = 0, iBestCount = 0;
  for (int i = 0; i < pBlock->iWidth * pBlock->iHeight; i++)
    aiCount[pPx[i]]++;
  if (aiCount[0x8F]) return byTint;
  for (int c = 1; c < 256; c++) {
    if (aiCount[c] > iBestCount) {
      iBest = c;
      iBestCount = aiCount[c];
    }
  }
  if (iBest == 0 || iBest == 0x8F) return byTint;
  return (uint8)iBest;
}

/* The ink box of one 1995 glyph (inkR < inkL when the block is empty). */
static void BlockInk(tBlockHeader *pFont, int iIdx, int *pL, int *pT, int *pR, int *pB)
{
  const tBlockHeader *pBlock = &pFont[iIdx];
  const uint8 *pPx = (const uint8 *)pFont + pBlock->iDataOffset;
  *pL = pBlock->iWidth; *pT = pBlock->iHeight; *pR = -1; *pB = -1;
  for (int y = 0; y < pBlock->iHeight; y++) {
    for (int x = 0; x < pBlock->iWidth; x++) {
      if (!pPx[y * pBlock->iWidth + x]) continue;
      if (x < *pL) *pL = x;
      if (x > *pR) *pR = x;
      if (y < *pT) *pT = y;
      if (y > *pB) *pB = y;
    }
  }
}

/* A picture screen is drawing with the modern look and there's room in the list. */
static bool picture_text_ready(void)
{
  return s_bScreen && g_bModernMenuFont && g_iCRTFilterMode == 0
      && menu_render_picture_ready(GetMenuRenderer()) && s_iCount < PICTURE_TEXT_MAX;
}

static PictureTextGlyph *picture_text_box(uint8 byKind, char ch, int iX, int iY, int iW, int iH)
{
  PictureTextGlyph *g = &s_glyphs[s_iCount++];
  memset(g, 0, sizeof(*g));
  g->ch = ch;
  g->byKind = byKind;
  g->nLine = s_nLine++;
  g->nCellX = (short)iX;
  g->nCellW = (short)iW;
  g->nBaseY = (short)iY;
  g->nCap = (short)iH;
  return g;
}

bool picture_text_car(tBlockHeader *pSheet, int iBlock, int iDesign, int iX, int iY)
{
  if (!pSheet || iDesign < 0 || iDesign > 7 || iBlock < 0 || !picture_text_ready())
    return false;
  const tBlockHeader *pBlock = &pSheet[iBlock];
  if (pBlock->iWidth <= 0 || pBlock->iHeight <= 0)
    return false;
  picture_text_box(PICTURE_TEXT_CAR, (char)iDesign, iX, iY, pBlock->iWidth, pBlock->iHeight);
  return true;
}

bool picture_text_skull(tBlockHeader *pSheet, int iX, int iY)
{
  if (!pSheet || !picture_text_ready())
    return false;
  /* The 1995 skull's colours: its lightest (the skull), its darkest (the
   * outline) and the commonest in between (the bones). Index 0 is see-through. */
  const tBlockHeader *pBlock = &pSheet[9];
  const uint8 *pPx = (const uint8 *)pSheet + pBlock->iDataOffset;
  int aiCount[256] = {0};
  for (int i = 0; i < pBlock->iWidth * pBlock->iHeight; i++)
    if (pPx[i]) aiCount[pPx[i]]++;
  int iLight = -1, iDark = -1, iLightSum = -1, iDarkSum = 1000;
  for (int c = 1; c < 256; c++) {
    if (!aiCount[c]) continue;
    int s = palette[c].byR + palette[c].byG + palette[c].byB;
    if (s > iLightSum) { iLightSum = s; iLight = c; }
    if (s < iDarkSum) { iDarkSum = s; iDark = c; }
  }
  if (iLight < 0)
    return false;
  int iMid = iLight, iMidCount = 0;
  for (int c = 1; c < 256; c++) {
    int s = palette[c].byR + palette[c].byG + palette[c].byB;
    if (aiCount[c] > iMidCount && s > iDarkSum + 30 && s < iLightSum - 20) { iMidCount = aiCount[c]; iMid = c; }
  }
  PictureTextGlyph *g = picture_text_box(PICTURE_TEXT_SKULL, 's', iX, iY, pBlock->iWidth, pBlock->iHeight);
  g->byColour = (uint8)iLight;
  g->byTint2 = (uint8)iMid;
  g->byTint3 = (uint8)iDark;
  return true;
}

bool picture_text_title(tBlockHeader *pSheet, int iIdx, int iX, int iY)
{
  if (!pSheet || iIdx < 0 || iIdx > 4 || !picture_text_ready())
    return false;
  /* The letters are the block's light pixels (white); their main colour is
   * kept as the tint, so the title fades with the screen's palette. */
  const tBlockHeader *pBlock = &pSheet[iIdx];
  const uint8 *pPx = (const uint8 *)pSheet + pBlock->iDataOffset;
  int l = pBlock->iWidth, t = pBlock->iHeight, r = -1, b = -1;
  int aiCount[256] = {0};
  for (int y = 0; y < pBlock->iHeight; y++) {
    for (int x = 0; x < pBlock->iWidth; x++) {
      uint8 c = pPx[y * pBlock->iWidth + x];
      if (palette[c].byR + palette[c].byG + palette[c].byB < 160) continue;
      aiCount[c]++;
      if (x < l) l = x;
      if (x > r) r = x;
      if (y < t) t = y;
      if (y > b) b = y;
    }
  }
  if (r < l) return false;
  int iBest = 0;
  for (int c = 1; c < 256; c++)
    if (aiCount[c] > aiCount[iBest]) iBest = c;
  PictureTextGlyph *g = &s_glyphs[s_iCount++];
  memset(g, 0, sizeof(*g));
  g->ch = (char)('0' + iIdx);
  g->byColour = (uint8)iBest;
  g->byKind = PICTURE_TEXT_TITLE;
  g->nLine = s_nLine++;
  g->nCellX = (short)(iX + l);
  g->nCellW = (short)(r - l + 1);
  g->nBaseY = (short)(iY + b + 1);
  g->nCap = (short)(b - t + 1);
  return true;
}

bool picture_text_capture(tBlockHeader *pFont, const char *szText,
                          const char *mappingTable, int *pCharVOffsets,
                          int iX, int iY, uint8 byColour, int iAlignment)
{
  if (!s_bScreen || !g_bModernMenuFont || g_iCRTFilterMode != 0 || !pFont || !szText)
    return false;

  bool bBold;
  if (mappingTable == font2_ascii) bBold = false;
  else if (mappingTable == font4_ascii) bBold = true;
  else return false;
  if (!menu_render_picture_ready(GetMenuRenderer()))
    return false;

  /* Capital height and baseline, from the font's H. */
  uint8 byH = (uint8)mappingTable['H'];
  if (byH == 0xFF) return false;
  int iL, iT, iR, iB;
  BlockInk(pFont, byH, &iL, &iT, &iR, &iB);
  if (iR < iL || iB - iT + 1 < 3) return false;
  int iCap = iB - iT + 1;
  int iBaseY = iY + (pCharVOffsets ? pCharVOffsets[byH] : 0) + iB + 1;

  /* The line's width and starting point, worked out as front_text does. */
  int iWidth = 0, iLen = 0;
  for (const char *p = szText; *p; p++, iLen++) {
    uint8 byMapped = (uint8)mappingTable[(uint8)*p];
    iWidth += (byMapped == 0xFF) ? 8 : pFont[byMapped].iWidth + 1;
  }
  if (s_iCount + iLen > PICTURE_TEXT_MAX) return false;
  /* A bold line is laid out whole, so every letter in it must have a modern
   * one; otherwise the line keeps its 1995 letters. */
  if (bBold) {
    for (const char *p = szText; *p; p++) {
      if (*p == '\n' || (uint8)mappingTable[(uint8)*p] == 0xFF) continue;
      if (!menu_render_gpu_font_char(true, mappingTable, *p)) return false;
    }
  }
  int iCurrX = iX;
  if (iAlignment == 2) iCurrX -= iWidth;
  else if (iAlignment == 1) iCurrX -= iWidth / 2;

  short nLine = s_nLine++;
  for (const char *p = szText; *p; p++) {
    if (*p == '\n') continue;
    uint8 byMapped = (uint8)mappingTable[(uint8)*p];
    char ch = (byMapped == 0xFF) ? ' ' : menu_render_gpu_font_char(bBold, mappingTable, *p);
    if (byMapped == 0xFF && !bBold) { iCurrX += 8; continue; }
    if (!ch) {
      int iCharY = iY + (pCharVOffsets ? pCharVOffsets[byMapped] : 0);
      front_letter(pFont, (uint8)*p, &iCurrX, &iCharY, mappingTable, byColour);
      continue;
    }
    PictureTextGlyph *g = &s_glyphs[s_iCount++];
    memset(g, 0, sizeof(*g));
    g->ch = ch;
    g->byColour = (bBold && byMapped != 0xFF) ? BlockColour(pFont, byMapped, byColour) : byColour;
    g->byKind = bBold ? PICTURE_TEXT_BOLD : PICTURE_TEXT_PLAIN;
    g->byAlign = (uint8)iAlignment;
    g->nLine = nLine;
    g->nCellX = (short)iCurrX;
    g->nBaseY = (short)iBaseY;
    g->nCap = (short)iCap;
    g->nLineX = (short)iX;
    g->nLineW = (short)iWidth;
    if (byMapped == 0xFF) {
      g->nCellW = 8;
      g->nInkL = 0;
      g->nInkR = -1;
      iCurrX += 8;
    } else {
      BlockInk(pFont, byMapped, &iL, &iT, &iR, &iB);
      g->nCellW = (short)pFont[byMapped].iWidth;
      g->nInkL = (short)iL;
      g->nInkR = (short)iR;
      iCurrX += pFont[byMapped].iWidth + 1;
    }
  }
  return true;
}

#endif
