/* FAT3D: the modern race HUD. See hud_hd.h. */
#include "hud_hd.h"
#include "func2.h" /* screen_pointer, scr_size */
#include "3d.h"    /* winw, winh, rev_vga, palette, SCRBUF_MAX_PIXELS */
#include <ctype.h>
#include <string.h>

/* Glyph sets in hud_font_hd.h (tools/make_hud_font.py). */
enum { SET_CHROME = 0, SET_SPEED = 1, SET_GEARNUM = 2, SET_WORD = 3,
       SET_BIG = 4, SET_MINI = 5, SET_SMALL = 6, SET_SKULL = 7 };

#define HUD_HD_MAX 512

static HudHDItem s_aItems[HUD_HD_MAX];
static int s_iCount;
static bool s_bActive;
static int s_iLayer;
static uint8 s_abyCover[SCRBUF_MAX_PIXELS];
static int s_iCoverW, s_iCoverH;
static bool s_bCovered;

void hud_hd_frame_begin(bool bActive)
{
  s_iCount = 0;
  s_iLayer = HUD_HD_LAYER_MAIN;
#if defined(IS_WASM)
  bActive = false;
#endif
  if (s_bCovered)
    memset(s_abyCover, 0, sizeof(s_abyCover));
  s_bCovered = false;
  s_bActive = bActive;
}

bool hud_hd_active(void) { return s_bActive; }
void hud_hd_set_layer(int iLayer) { s_iLayer = iLayer; }
int hud_hd_count(void) { return s_bActive ? s_iCount : 0; }
const HudHDItem *hud_hd_items(void) { return s_aItems; }

const uint8 *hud_hd_coverage(int *piW, int *piH)
{
  if (!s_bActive || !s_bCovered) return NULL;
  *piW = s_iCoverW;
  *piH = s_iCoverH;
  return s_abyCover;
}

#if defined(IS_WASM)

bool hud_hd_text(tBlockHeader *pSheet, int iIdx, char ch, int iX, int iY,
                 float fSX, float fSY, uint8 byTint)
{
  (void)pSheet; (void)iIdx; (void)ch; (void)iX; (void)iY; (void)fSX; (void)fSY; (void)byTint;
  return false;
}
bool hud_hd_panel(int iIdx, uint8 *pDest) { (void)iIdx; (void)pDest; return false; }
bool hud_hd_icon(int iIdx, uint8 *pDest) { (void)iIdx; (void)pDest; return false; }
const uint8 *hud_hd_dial(uint8 *pDest, tBlockHeader *pDial) { (void)pDest; (void)pDial; return NULL; }

#else

static bool IsBlack(uint8 byIdx)
{
  return palette[byIdx].byR + palette[byIdx].byG + palette[byIdx].byB < 6;
}

/* Marks the HUD pixels a glyph's block covers (for HUD scale's pieces; the
 * message layer is never scaled, so its glyphs don't count). */
static void Cover(float fX0, float fY0, float fX1, float fY1)
{
  if (s_iLayer != HUD_HD_LAYER_MAIN) return;
  if (winw <= 0 || winh <= 0 || winw * winh > SCRBUF_MAX_PIXELS) return;
  int x0 = (int)fX0, y0 = (int)fY0, x1 = (int)(fX1 + 0.999f), y1 = (int)(fY1 + 0.999f);
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > winw) x1 = winw;
  if (y1 > winh) y1 = winh;
  for (int y = y0; y < y1; y++)
    memset(&s_abyCover[y * winw + x0], 1, (size_t)(x1 > x0 ? x1 - x0 : 0));
  s_iCoverW = winw;
  s_iCoverH = winh;
  s_bCovered = true;
}

static bool Add(int iSet, char code, float fX0, float fY0, float fX1, float fY1,
                unsigned short uiTint, bool bFaceFit, float fOutline)
{
  if (s_iCount >= HUD_HD_MAX || fX1 <= fX0 || fY1 <= fY0) return false;
  int iGlyph = scene_render_gpu_hud_glyph(iSet, code);
  if (iGlyph < 0) return false;
  HudHDItem *pItem = &s_aItems[s_iCount++];
  pItem->x0 = fX0;
  pItem->y0 = fY0;
  pItem->x1 = fX1;
  pItem->y1 = fY1;
  pItem->nGlyph = (short)iGlyph;
  pItem->uiTint = uiTint;
  pItem->byLayer = (uint8)s_iLayer;
  pItem->byFaceFit = bFaceFit ? 1 : 0;
  pItem->fOutline = fOutline;
  return true;
}

/* Draws the chosen pixels of a block into the HUD layer, sx by sy HUD
 * pixels per block pixel (bBlackOnly: only black ones; else all but the
 * rows in [iSkipY0, iSkipY1]). */
static void BlitSome(const tBlockHeader *pBlock, const uint8 *pPx, int iX, int iY,
                     float fSX, float fSY, bool bBlackOnly, int iSkipY0, int iSkipY1)
{
  if (!screen_pointer) return;
  for (int py = 0; py < pBlock->iHeight; py++) {
    if (!bBlackOnly && py >= iSkipY0 && py <= iSkipY1) continue;
    int dy0 = iY + (int)(py * fSY), dy1 = iY + (int)((py + 1) * fSY);
    for (int px = 0; px < pBlock->iWidth; px++) {
      uint8 c = pPx[py * pBlock->iWidth + px];
      if (!c || (bBlackOnly && !IsBlack(c))) continue;
      int dx0 = iX + (int)(px * fSX), dx1 = iX + (int)((px + 1) * fSX);
      for (int dy = dy0; dy < dy1; dy++) {
        if (dy < 0 || dy >= winh) continue;
        for (int dx = dx0; dx < dx1; dx++)
          if (dx >= 0 && dx < winw)
            screen_pointer[dy * winw + dx] = c;
      }
    }
  }
}

/* Ink box of a block (bFaceOnly: only its non-black pixels); false if none. */
static bool Ink(const tBlockHeader *pBlock, const uint8 *pPx, bool bFaceOnly,
                int iRow0, int iRow1, int *pL, int *pT, int *pR, int *pB)
{
  *pL = pBlock->iWidth; *pT = pBlock->iHeight; *pR = -1; *pB = -1;
  for (int y = iRow0; y <= iRow1 && y < pBlock->iHeight; y++) {
    for (int x = 0; x < pBlock->iWidth; x++) {
      uint8 c = pPx[y * pBlock->iWidth + x];
      if (!c || (bFaceOnly && IsBlack(c))) continue;
      if (x < *pL) *pL = x;
      if (x > *pR) *pR = x;
      if (y < *pT) *pT = y;
      if (y > *pB) *pB = y;
    }
  }
  return *pR >= *pL;
}

bool hud_hd_text(tBlockHeader *pSheet, int iIdx, char ch, int iX, int iY,
                 float fSX, float fSY, uint8 byTint)
{
  if (!s_bActive || !pSheet || iIdx < 0 || fSX <= 0.0f || fSY <= 0.0f) return false;
  int iSet;
  if (pSheet == rev_vga[0]) iSet = SET_MINI;
  else if (pSheet == rev_vga[1]) iSet = SET_SMALL;
  else if (pSheet == rev_vga[3]) iSet = SET_BIG;
  else return false;
  char code = (char)toupper((unsigned char)ch);
  if (scene_render_gpu_hud_glyph(iSet, code) < 0) return false;

  const tBlockHeader *pBlock = &pSheet[iIdx];
  const uint8 *pPx = (const uint8 *)pSheet + pBlock->iDataOffset;
  int l, t, r, b;
  /* The tiny font is white letters on black cells: the letter is replaced,
   * the cell stays. The tiny and small fonts are fitted by their white face,
   * so each modern letter fills the 1995 letter's face (they are wide and
   * nearly touch) with its outline round it; the zoom font by its whole ink. */
  bool bMini = iSet == SET_MINI;
  bool bFace = iSet != SET_BIG;
  if (!Ink(pBlock, pPx, bFace, 0, pBlock->iHeight - 1, &l, &t, &r, &b)) return false;
  /* Their outline is drawn, the same thickness all round: one 1995 pixel for
   * the small text (as the 1995 font has), half for the tiny text (which
   * keeps its black cells; the outline just keeps it clear of other pieces). */
  float fOutline = iSet == SET_SMALL ? fSY : bMini ? 0.5f * fSY : 0.0f;
  /* The small letters' soft edges make them look slimmer than the hard-edged
   * 1995 ones (measured: 35-38 against 40 screen pixels), so they are made
   * 4% wider on each side. */
  float fWiden = iSet == SET_SMALL ? 0.04f * (r + 1 - l) * fSX : 0.0f;
  if (!Add(iSet, code, iX + l * fSX - fWiden, iY + t * fSY, iX + (r + 1) * fSX + fWiden,
           iY + (b + 1) * fSY, iSet == SET_BIG ? HUD_HD_NO_TINT : byTint, bFace, fOutline))
    return false;
  if (bMini)
    BlitSome(pBlock, pPx, iX, iY, fSX, fSY, true, 0, -1);
  Cover((float)iX, (float)iY, iX + pBlock->iWidth * fSX, iY + pBlock->iHeight * fSY);
  return true;
}

bool hud_hd_panel(int iIdx, uint8 *pDest)
{
  if (!s_bActive || !rev_vga[2] || !screen_pointer || !pDest || winw <= 0) return false;
  int iSet;
  char code;
  if (iIdx >= 1 && iIdx <= 8) { iSet = SET_GEARNUM; code = "RN123456"[iIdx - 1]; }
  else if (iIdx >= 9 && iIdx <= 18) { iSet = SET_SPEED; code = (char)('0' + iIdx - 9); }
  else if (iIdx == 20) { iSet = SET_WORD; code = 'L'; }
  else if (iIdx == 21) { iSet = SET_WORD; code = 'P'; }
  else if (iIdx >= 22 && iIdx <= 31) { iSet = SET_CHROME; code = (char)('0' + iIdx - 22); }
  else if (iIdx == 32) { iSet = SET_WORD; code = 'k'; }
  else if (iIdx == 33) { iSet = SET_WORD; code = 'm'; }
  else return false;

  ptrdiff_t off = pDest - screen_pointer;
  if (off < 0) return false;
  int iX = (int)(off % winw), iY = (int)(off / winw);
  float s = (float)scr_size / 64.0f;
  const tBlockHeader *pBlock = &rev_vga[2][iIdx];
  const uint8 *pPx = (const uint8 *)rev_vga[2] + pBlock->iDataOffset;
  int l, t, r, b;

  if (iIdx == 21) {
    /* POS sits between two black bars, which are rows starting at the
     * block's left edge; the letters are the rows between them. */
    int y0 = -1, y1 = -1;
    for (int y = 0; y < pBlock->iHeight; y++) {
      if (pPx[y * pBlock->iWidth] == 0) {
        if (y0 < 0) y0 = y;
        y1 = y;
      }
    }
    if (y0 < 0 || !Ink(pBlock, pPx, false, y0, y1, &l, &t, &r, &b)) return false;
    if (!Add(iSet, code, iX + l * s, iY + t * s, iX + (r + 1) * s, iY + (b + 1) * s, HUD_HD_NO_TINT, false, 0.0f))
      return false;
    BlitSome(pBlock, pPx, iX, iY, s, s, false, y0, y1);
    Cover((float)iX, (float)iY, iX + pBlock->iWidth * s, iY + pBlock->iHeight * s);
    return true;
  }

  if (!Ink(pBlock, pPx, false, 0, pBlock->iHeight - 1, &l, &t, &r, &b)) return false;
  if (!Add(iSet, code, iX + l * s, iY + t * s, iX + (r + 1) * s, iY + (b + 1) * s, HUD_HD_NO_TINT, false, 0.0f))
    return false;
  Cover((float)iX, (float)iY, iX + pBlock->iWidth * s, iY + pBlock->iHeight * s);
  return true;
}

/* GEAR on the rev dial: grey letters on its black band. */
/* The kill skull (rev_vga[4] block 8): the results screens' modern skull,
 * its four layers tinted with the 1995 icon's own colours: its lightest (the
 * skull), its darkest (the outline) and the commonest in between (the bones
 * and shading), as picture_text_skull does on the results screens. */
bool hud_hd_icon(int iIdx, uint8 *pDest)
{
  if (iIdx != 8 || !s_bActive || !rev_vga[4] || !screen_pointer || !pDest || winw <= 0) return false;
  ptrdiff_t off = pDest - screen_pointer;
  if (off < 0) return false;
  int iX = (int)(off % winw), iY = (int)(off / winw);
  float s = (float)scr_size / 64.0f;
  const tBlockHeader *pBlock = &rev_vga[4][iIdx];
  const uint8 *pPx = (const uint8 *)rev_vga[4] + pBlock->iDataOffset;
  int aiCount[256] = {0};
  for (int i = 0; i < pBlock->iWidth * pBlock->iHeight; i++)
    if (pPx[i]) aiCount[pPx[i]]++;
  int iLight = -1, iDark = -1, iLightSum = -1, iDarkSum = 1000;
  for (int c = 1; c < 256; c++) {
    if (!aiCount[c]) continue;
    int iSum = palette[c].byR + palette[c].byG + palette[c].byB;
    if (iSum > iLightSum) { iLightSum = iSum; iLight = c; }
    if (iSum < iDarkSum) { iDarkSum = iSum; iDark = c; }
  }
  if (iLight < 0) return false;
  int iMid = iLight, iMidCount = 0;
  for (int c = 1; c < 256; c++) {
    int iSum = palette[c].byR + palette[c].byG + palette[c].byB;
    if (aiCount[c] > iMidCount && iSum > iDarkSum + 30 && iSum < iLightSum - 20) { iMidCount = aiCount[c]; iMid = c; }
  }
  int l, t, r, b;
  if (!Ink(pBlock, pPx, false, 0, pBlock->iHeight - 1, &l, &t, &r, &b)) return false;
  static const char acLayer[4] = { 's', 'b', 'S', 'h' };
  const int aiTint[4] = { iDark, iMid, iLight, iMid };
  int iFirst = s_iCount;
  for (int k = 0; k < 4; k++) {
    if (!Add(SET_SKULL, acLayer[k], iX + l * s, iY + t * s, iX + (r + 1) * s, iY + (b + 1) * s,
             (unsigned short)aiTint[k], false, 0.0f)) {
      s_iCount = iFirst;   /* all four layers or none */
      return false;
    }
  }
  Cover((float)iX, (float)iY, iX + pBlock->iWidth * s, iY + pBlock->iHeight * s);
  return true;
}

#define DIAL_GEAR_X0 49
#define DIAL_GEAR_Y0 53
#define DIAL_GEAR_X1 62
#define DIAL_GEAR_Y1 58

const uint8 *hud_hd_dial(uint8 *pDest, tBlockHeader *pDial)
{
  static uint8 s_abySkip[256 * 256];
  if (!s_bActive || !pDial || !screen_pointer || !pDest || winw <= 0) return NULL;
  const uint8 *pPx = (const uint8 *)pDial + pDial->iDataOffset;
  int w = pDial->iWidth, h = pDial->iHeight;
  if (w * h > (int)sizeof(s_abySkip) || w <= DIAL_GEAR_X1 || h <= DIAL_GEAR_Y1) return NULL;
  memset(s_abySkip, 0, (size_t)(w * h));
  /* The letters' pixels become the band's black, so no gaps open between
   * the modern letters. */
  uint8 byBlack = 0;
  for (int y = DIAL_GEAR_Y0; y <= DIAL_GEAR_Y1 && !byBlack; y++)
    for (int x = DIAL_GEAR_X0; x <= DIAL_GEAR_X1 && !byBlack; x++)
      if (pPx[y * w + x] && IsBlack(pPx[y * w + x])) byBlack = pPx[y * w + x];
  if (!byBlack) return NULL;
  int l = w, t = h, r = -1, b = -1;
  for (int y = DIAL_GEAR_Y0; y <= DIAL_GEAR_Y1; y++) {
    for (int x = DIAL_GEAR_X0; x <= DIAL_GEAR_X1; x++) {
      uint8 c = pPx[y * w + x];
      if (!c || IsBlack(c)) continue;
      s_abySkip[y * w + x] = byBlack;
      if (x < l) l = x;
      if (x > r) r = x;
      if (y < t) t = y;
      if (y > b) b = y;
    }
  }
  if (r < l) return NULL;
  ptrdiff_t off = pDest - screen_pointer;
  if (off < 0) return NULL;
  int iX = (int)(off % winw), iY = (int)(off / winw);
  float s = (float)scr_size / 64.0f;
  if (!Add(SET_WORD, 'G', iX + l * s, iY + t * s, iX + (r + 1) * s, iY + (b + 1) * s, HUD_HD_NO_TINT, false, 0.0f))
    return NULL;
  return s_abySkip;
}

#endif
