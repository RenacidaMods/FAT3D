#include "menu_art.h"
#include "menu_art_hd.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* FAT3D: "Sharp menu pictures" (see menu_art.h). */

#define BG_SCALE        4       /* the background is soft: 4x is plenty */
#define PIC_RADIUS      2       /* menu_art_make_picture: edge-keeping smoothing */
#define PIC_SPACE_SIGMA 1.0f
#define PIC_RANGE_SIGMA 20.0f   /* colour distance (0..255 RGB) that still blends */
#define BG_SIGMA        1.6f    /* blur in 1995 pixels: removes the colour steps, keeps the swirl */
#define BG_RADIUS       5
#define ICON_EDGE       0.2f    /* half-width of the sharpened edge (0..0.5 of the colour change) */
#define ICON_CONTRAST   40.0f   /* colour differences below this are gradients: left soft */
#define ICON_OUTLINE_SIGMA  0.8f    /* blur of the outline (see-through edge) before sharpening */
#define ICON_COLOUR_SIGMA   0.5f    /* and of the colours: thin lines (trophy handles) survive it */
#define WORD_BINS       40      /* glow profile: half-pixel steps out to 20 pixels */

typedef float RGBf[3];

static uint64 fingerprint(const uint8 *pixels, int w, int h)
{
    uint64 hash = 0xCBF29CE484222325ULL;
    uint8 head[8] = { (uint8)w, (uint8)(w >> 8), (uint8)(w >> 16), (uint8)(w >> 24),
                      (uint8)h, (uint8)(h >> 8), (uint8)(h >> 16), (uint8)(h >> 24) };
    for (int i = 0; i < 8; i++) {
        hash ^= head[i];
        hash *= 0x100000001B3ULL;
    }
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) {
        hash ^= pixels[i];
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

/* The palette as 0..255 floats (tColor holds 6-bit values). */
static void palette_rgb(const tColor *pal, RGBf *out)
{
    for (int i = 0; i < 256; i++) {
        out[i][0] = (float)((pal[i].byR * 255) / 63);
        out[i][1] = (float)((pal[i].byG * 255) / 63);
        out[i][2] = (float)((pal[i].byB * 255) / 63);
    }
}

/* Catmull-Rom weights for the source pixels at offsets -1, 0, 1, 2. */
static void cubic_weights(float t, float *w)
{
    float t2 = t * t, t3 = t2 * t;
    w[0] = (-t3 + 2.0f * t2 - t) * 0.5f;
    w[1] = (3.0f * t3 - 5.0f * t2 + 2.0f) * 0.5f;
    w[2] = (-3.0f * t3 + 4.0f * t2 + t) * 0.5f;
    w[3] = (t3 - t2) * 0.5f;
}

typedef struct { int src[4]; float w[4]; } Taps;

/* Taps for scaling n source pixels up by `scale` (pixel centres aligned). */
static Taps *make_taps(int n, int scale)
{
    int big = n * scale;
    Taps *t = malloc(sizeof(Taps) * (size_t)big);
    if (!t) return NULL;
    for (int X = 0; X < big; X++) {
        float u = ((float)X + 0.5f) / (float)scale - 0.5f;
        int x0 = (int)floorf(u);
        cubic_weights(u - (float)x0, t[X].w);
        for (int i = 0; i < 4; i++) {
            int s = x0 - 1 + i;
            t[X].src[i] = s < 0 ? 0 : (s >= n ? n - 1 : s);
        }
    }
    return t;
}

static uint8 to_byte(float v)
{
    return v <= 0.0f ? 0 : (v >= 255.0f ? 255 : (uint8)v);
}

/* A small fixed noise in 0..1, to round the smoothed background without
 * new colour steps. */
static float noise(uint32 x, uint32 y)
{
    uint32 h = x * 0x8DA6B343u ^ y * 0xD8163841u;
    h ^= h >> 13; h *= 0x5BD1E995u; h ^= h >> 15;
    return (float)(h & 0xFFFF) / 65536.0f;
}

/* Gaussian blur of channel `from` of a w x h image with `stride` floats a
 * pixel, into channel `to` (edges clamped). tmp: w * h floats. */
static void blur_channel(float *img, int stride, int from, int to, int w, int h, float sigma, float *tmp)
{
    int radius = (int)ceilf(sigma * 3.0f);
    float k[16];
    if (radius > 7) radius = 7;
    for (int i = -radius; i <= radius; i++)
        k[i + radius] = expf(-(float)(i * i) / (2.0f * sigma * sigma));
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float s = 0.0f, ws = 0.0f;
            for (int i = -radius; i <= radius; i++) {
                int xx = x + i < 0 ? 0 : (x + i >= w ? w - 1 : x + i);
                s += k[i + radius] * img[stride * (y * w + xx) + from];
                ws += k[i + radius];
            }
            tmp[y * w + x] = s / ws;
        }
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float s = 0.0f, ws = 0.0f;
            for (int j = -radius; j <= radius; j++) {
                int yy = y + j < 0 ? 0 : (y + j >= h ? h - 1 : y + j);
                s += k[j + radius] * tmp[yy * w + x];
                ws += k[j + radius];
            }
            img[stride * (y * w + x) + to] = s / ws;
        }
    }
}

static float smoothstep_edge(float t, float half)
{
    float x = (t - (0.5f - half)) / (2.0f * half);
    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return x * x * (3.0f - 2.0f * x);
}

//-------------------------------------------------------------------------------------------------
// The background: smoothed within each region (the black panel's columns and the rest), so the
// colour steps and dither stripes go but the panel's edges stay straight, then scaled up 4x.

static uint8 *make_background(const uint8 *idx, int w, int h, const RGBf *lut, int *pW, int *pH)
{
    int W = w * BG_SCALE, H = h * BG_SCALE;
    uint8 *panel = calloc((size_t)w, 1);
    float *a = malloc(sizeof(float) * 3 * (size_t)w * h);
    float *b = malloc(sizeof(float) * 3 * (size_t)w * h);
    float *wide = malloc(sizeof(float) * 3 * (size_t)W * h);
    uint8 *out = malloc((size_t)W * H * 4);
    Taps *tx = make_taps(w, BG_SCALE), *ty = make_taps(h, BG_SCALE);
    if (!panel || !a || !b || !wide || !out || !tx || !ty) {
        free(panel); free(a); free(b); free(wide); free(out); free(tx); free(ty);
        return NULL;
    }

    /* The panel: columns that are (almost) all black. */
    for (int x = 0; x < w; x++) {
        int dark = 0;
        for (int y = 0; y < h; y++) {
            const float *c = lut[idx[y * w + x]];
            if (c[0] + c[1] + c[2] < 30.0f) dark++;
        }
        panel[x] = dark * 100 >= h * 97;
    }

    float k[2 * BG_RADIUS + 1];
    for (int i = -BG_RADIUS; i <= BG_RADIUS; i++)
        k[i + BG_RADIUS] = expf(-(float)(i * i) / (2.0f * BG_SIGMA * BG_SIGMA));

    /* blur across, within the region */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float s[3] = { 0, 0, 0 }, ws = 0.0f;
            for (int i = -BG_RADIUS; i <= BG_RADIUS; i++) {
                int xx = x + i;
                if (xx < 0 || xx >= w || panel[xx] != panel[x]) continue;
                const float *c = lut[idx[y * w + xx]];
                float kw = k[i + BG_RADIUS];
                s[0] += kw * c[0]; s[1] += kw * c[1]; s[2] += kw * c[2];
                ws += kw;
            }
            float *o = &a[3 * (y * w + x)];
            o[0] = s[0] / ws; o[1] = s[1] / ws; o[2] = s[2] / ws;
        }
    }
    /* and down */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float s[3] = { 0, 0, 0 }, ws = 0.0f;
            for (int j = -BG_RADIUS; j <= BG_RADIUS; j++) {
                int yy = y + j;
                if (yy < 0 || yy >= h) continue;
                const float *c = &a[3 * (yy * w + x)];
                float kw = k[j + BG_RADIUS];
                s[0] += kw * c[0]; s[1] += kw * c[1]; s[2] += kw * c[2];
                ws += kw;
            }
            float *o = &b[3 * (y * w + x)];
            o[0] = s[0] / ws; o[1] = s[1] / ws; o[2] = s[2] / ws;
        }
    }

    /* scale up across (taps from the target pixel's own region only) */
    for (int X = 0; X < W; X++) {
        int nearest = X / BG_SCALE;
        float ws = 0.0f;
        for (int i = 0; i < 4; i++) {
            if (panel[tx[X].src[i]] != panel[nearest]) tx[X].w[i] = 0.0f;
            ws += tx[X].w[i];
        }
        if (ws < 0.2f) {
            for (int i = 0; i < 4; i++) { tx[X].src[i] = nearest; tx[X].w[i] = 0.25f; }
        } else {
            for (int i = 0; i < 4; i++) tx[X].w[i] /= ws;
        }
    }
    for (int y = 0; y < h; y++) {
        for (int X = 0; X < W; X++) {
            float s[3] = { 0, 0, 0 };
            for (int i = 0; i < 4; i++) {
                const float *c = &b[3 * (y * w + tx[X].src[i])];
                s[0] += tx[X].w[i] * c[0]; s[1] += tx[X].w[i] * c[1]; s[2] += tx[X].w[i] * c[2];
            }
            float *o = &wide[3 * ((size_t)y * W + X)];
            o[0] = s[0]; o[1] = s[1]; o[2] = s[2];
        }
    }
    /* and down, rounding with a little noise */
    for (int Y = 0; Y < H; Y++) {
        for (int X = 0; X < W; X++) {
            float s[3] = { 0, 0, 0 };
            for (int j = 0; j < 4; j++) {
                const float *c = &wide[3 * ((size_t)ty[Y].src[j] * W + X)];
                s[0] += ty[Y].w[j] * c[0]; s[1] += ty[Y].w[j] * c[1]; s[2] += ty[Y].w[j] * c[2];
            }
            float n = noise((uint32)X, (uint32)Y);
            uint8 *o = &out[4 * ((size_t)Y * W + X)];
            o[0] = to_byte(s[0] + n); o[1] = to_byte(s[1] + n); o[2] = to_byte(s[2] + n);
            o[3] = 255;
        }
    }
    free(panel); free(a); free(b); free(wide); free(tx); free(ty);
    *pW = W; *pH = H;
    return out;
}

//-------------------------------------------------------------------------------------------------
// Icons and badges: scaled up smoothly, then each pixel's colour is pushed along the line between
// the darkest and lightest colour round it, so an edge between two colours becomes a crisp,
// smooth curve; near colours (gradients) are left soft. Index 0 is see-through, sharpened alike.

static uint8 *make_icon(const uint8 *idx, int w, int h, const RGBf *lut, int *pW, int *pH)
{
    const int S = MENU_ART_HD_SCALE;
    int W = w * S, H = h * S;
    /* per pixel: r*a, g*a, b*a, a (blurred a little, so a thin anti-aliased
     * rim sharpens to a smooth line, not specks) and a blurred more for the
     * outline (pixel steps along a gentle curve are too long for the
     * sharpening alone to smooth) */
    float *pre = malloc(sizeof(float) * 5 * (size_t)w * h);
    float *tmp = malloc(sizeof(float) * (size_t)w * h);
    float *lo = malloc(sizeof(float) * 3 * (size_t)w * h);
    float *hi = malloc(sizeof(float) * 3 * (size_t)w * h);
    uint8 *range = calloc((size_t)w * h, 1);                     /* lo and hi are set */
    float *wide = malloc(sizeof(float) * 5 * (size_t)W * h);
    uint8 *out = malloc((size_t)W * H * 4);
    Taps *tx = make_taps(w, S), *ty = make_taps(h, S);
    if (!pre || !tmp || !lo || !hi || !range || !wide || !out || !tx || !ty) {
        free(pre); free(tmp); free(lo); free(hi); free(range); free(wide); free(out); free(tx); free(ty);
        return NULL;
    }
    for (int p = 0; p < w * h; p++) {
        float al = idx[p] ? 1.0f : 0.0f;
        const float *c = lut[idx[p]];
        pre[5 * p + 0] = c[0] * al; pre[5 * p + 1] = c[1] * al; pre[5 * p + 2] = c[2] * al;
        pre[5 * p + 3] = al;
    }
    blur_channel(pre, 5, 3, 4, w, h, ICON_OUTLINE_SIGMA, tmp);   /* the outline */
    for (int ch = 0; ch < 4; ch++)                                 /* the colours, a little */
        blur_channel(pre, 5, ch, ch, w, h, ICON_COLOUR_SIGMA, tmp);
    /* darkest and lightest visible colour in each 3x3 */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float lol = 1e9f, hil = -1e9f;
            int p = y * w + x;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int yy = y + dy, xx = x + dx;
                    if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                    uint8 v = idx[yy * w + xx];
                    if (!v) continue;
                    const float *c = lut[v];
                    float l = c[0] + c[1] + c[2];
                    if (l < lol) { lol = l; memcpy(&lo[3 * p], c, sizeof(RGBf)); }
                    if (l > hil) { hil = l; memcpy(&hi[3 * p], c, sizeof(RGBf)); }
                    range[p] = 1;
                }
            }
        }
    }
    for (int y = 0; y < h; y++) {
        for (int X = 0; X < W; X++) {
            float s[5] = { 0, 0, 0, 0, 0 };
            for (int i = 0; i < 4; i++) {
                const float *c = &pre[5 * (y * w + tx[X].src[i])];
                for (int k = 0; k < 5; k++) s[k] += tx[X].w[i] * c[k];
            }
            memcpy(&wide[5 * ((size_t)y * W + X)], s, sizeof(s));
        }
    }
    const float *see = lut[0];
    for (int Y = 0; Y < H; Y++) {
        int sy = Y / S;
        for (int X = 0; X < W; X++) {
            float s[5] = { 0, 0, 0, 0, 0 };
            for (int j = 0; j < 4; j++) {
                const float *c = &wide[5 * ((size_t)ty[Y].src[j] * W + X)];
                for (int k = 0; k < 5; k++) s[k] += ty[Y].w[j] * c[k];
            }
            float al = s[3] < 0.0f ? 0.0f : (s[3] > 1.0f ? 1.0f : s[3]);
            float c[3] = { 0, 0, 0 };
            if (al > 1e-3f) { c[0] = s[0] / al; c[1] = s[1] / al; c[2] = s[2] / al; }
            int p = sy * w + X / S;
            if (range[p]) {
                const float *l = &lo[3 * p], *u = &hi[3 * p];
                float d[3] = { u[0] - l[0], u[1] - l[1], u[2] - l[2] };
                float dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                if (dd > ICON_CONTRAST * ICON_CONTRAST) {
                    float t = ((c[0] - l[0]) * d[0] + (c[1] - l[1]) * d[1] + (c[2] - l[2]) * d[2]) / dd;
                    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
                    float push = smoothstep_edge(t, ICON_EDGE) - t;
                    c[0] += push * d[0]; c[1] += push * d[1]; c[2] += push * d[2];
                }
            }
            float a2 = smoothstep_edge(s[4] < 0.0f ? 0.0f : (s[4] > 1.0f ? 1.0f : s[4]), ICON_EDGE);
            uint8 *o = &out[4 * ((size_t)Y * W + X)];
            if (a2 <= 0.0f) { c[0] = see[0]; c[1] = see[1]; c[2] = see[2]; }
            o[0] = to_byte(c[0] + 0.5f); o[1] = to_byte(c[1] + 0.5f); o[2] = to_byte(c[2] + 0.5f);
            o[3] = to_byte(a2 * 255.0f + 0.5f);
        }
    }
    free(pre); free(tmp); free(lo); free(hi); free(range); free(wide); free(tx); free(ty);
    *pW = W; *pH = H;
    return out;
}

//-------------------------------------------------------------------------------------------------
// Words: the sharp letters from the atlas, filled with the 1995 letters' colour; round them
// either nothing (the headings sit on the background) or the 1995 glow, measured by distance
// from the letters and laid out again round the sharp ones.

static uint8 *s_atlas;          /* letter coverage, 0..255 */
static int s_atlasW, s_atlasH;
static bool s_atlasTried;

static bool load_atlas(void)
{
    if (s_atlas || s_atlasTried) return s_atlas != NULL;
    s_atlasTried = true;
    SDL_IOStream *io = SDL_IOFromConstMem(menu_art_png, menu_art_png_size);
    SDL_Surface *loaded = io ? IMG_Load_IO(io, true) : NULL;
    SDL_Surface *rgba = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : NULL;
    if (loaded) SDL_DestroySurface(loaded);
    if (rgba) {
        s_atlas = malloc((size_t)rgba->w * rgba->h);
        if (s_atlas) {
            s_atlasW = rgba->w;
            s_atlasH = rgba->h;
            for (int y = 0; y < rgba->h; y++) {
                const uint8 *row = (const uint8 *)rgba->pixels + (size_t)y * rgba->pitch;
                for (int x = 0; x < rgba->w; x++)
                    s_atlas[(size_t)y * rgba->w + x] = row[4 * x];
            }
        }
        SDL_DestroySurface(rgba);
    }
    if (!s_atlas)
        SDL_Log("Sharp menu pictures: could not load the letters (%s); 1995 words kept", SDL_GetError());
    return s_atlas != NULL;
}

/* Distance (in pixels, 1 and 1.41 steps) from each pixel to the nearest
 * `inside` one. */
static void chamfer(float *d, const uint8 *inside, int w, int h)
{
    const float A = 1.0f, B = 1.41421356f, FAR = 1e6f;
    for (int p = 0; p < w * h; p++)
        d[p] = inside[p] ? 0.0f : FAR;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float *v = &d[y * w + x];
            if (x > 0 && v[-1] + A < *v) *v = v[-1] + A;
            if (y > 0) {
                if (v[-w] + A < *v) *v = v[-w] + A;
                if (x > 0 && v[-w - 1] + B < *v) *v = v[-w - 1] + B;
                if (x < w - 1 && v[-w + 1] + B < *v) *v = v[-w + 1] + B;
            }
        }
    }
    for (int y = h - 1; y >= 0; y--) {
        for (int x = w - 1; x >= 0; x--) {
            float *v = &d[y * w + x];
            if (x < w - 1 && v[1] + A < *v) *v = v[1] + A;
            if (y < h - 1) {
                if (v[w] + A < *v) *v = v[w] + A;
                if (x < w - 1 && v[w + 1] + B < *v) *v = v[w + 1] + B;
                if (x > 0 && v[w - 1] + B < *v) *v = v[w - 1] + B;
            }
        }
    }
}

static uint8 *make_word(const uint8 *idx, int w, int h, const RGBf *lut, const MenuArtEntry *e,
                        int *pW, int *pH)
{
    const int S = MENU_ART_HD_SCALE;
    int W = w * S, H = h * S;
    if (!load_atlas() || e->ax < 0 || e->ax + W > s_atlasW || e->ay + H > s_atlasH)
        return NULL;
    const uint8 *M = s_atlas + (size_t)e->ay * s_atlasW + e->ax;
    float *cover = malloc(sizeof(float) * (size_t)w * h);
    uint8 *letter = malloc((size_t)w * h);
    float *dist = malloc(sizeof(float) * (size_t)w * h);
    uint8 *inside = malloc((size_t)W * H);
    float *distHD = malloc(sizeof(float) * (size_t)W * H);
    uint8 *out = malloc((size_t)W * H * 4);
    if (!cover || !letter || !dist || !inside || !distHD || !out) {
        free(cover); free(letter); free(dist); free(inside); free(distHD); free(out);
        return NULL;
    }

    /* the sharp letters' coverage of each 1995 pixel */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int s = 0;
            for (int j = 0; j < S; j++)
                for (int i = 0; i < S; i++)
                    s += M[(size_t)(y * S + j) * s_atlasW + x * S + i];
            cover[y * w + x] = (float)s / (255.0f * S * S);
            letter[y * w + x] = cover[y * w + x] >= 0.5f;
        }
    }
    /* fill: the commonest colour inside the 1995 letters (see-through if
     * that's index 0); the commonest, so their anti-aliased edges don't tint it */
    int histogram[256];
    memset(histogram, 0, sizeof(histogram));
    for (int p = 0; p < w * h; p++)
        if (cover[p] >= 0.9f) histogram[idx[p]]++;
    int fillIdx = 0;
    for (int i = 1; i < 256; i++)
        if (histogram[i] > histogram[fillIdx]) fillIdx = i;
    float fill[3], fillA = fillIdx ? 1.0f : 0.0f;
    memcpy(fill, lut[fillIdx], sizeof(fill));

    /* the glow: colour and cover by distance from the 1995 letters */
    float glow[WORD_BINS][3], glowA[WORD_BINS];
    memset(glow, 0, sizeof(glow));
    memset(glowA, 0, sizeof(glowA));
    if (e->outside == MENU_ART_OUTSIDE_GLOW) {
        float sum[WORD_BINS][3], sumA[WORD_BINS];
        int count[WORD_BINS];
        memset(sum, 0, sizeof(sum)); memset(sumA, 0, sizeof(sumA)); memset(count, 0, sizeof(count));
        chamfer(dist, letter, w, h);
        for (int p = 0; p < w * h; p++) {
            if (letter[p]) continue;
            int bin = (int)(dist[p] * 2.0f);
            if (bin >= WORD_BINS) continue;
            count[bin]++;
            if (!idx[p]) continue;
            const float *c = lut[idx[p]];
            sum[bin][0] += c[0]; sum[bin][1] += c[1]; sum[bin][2] += c[2];
            sumA[bin] += 1.0f;
        }
        int first = -1, last = -1;
        for (int bin = 0; bin < WORD_BINS; bin++) {
            if (!count[bin]) continue;
            if (first < 0) first = bin;
            last = bin;
            glowA[bin] = sumA[bin] / (float)count[bin];
            if (sumA[bin] > 0.0f)
                for (int k = 0; k < 3; k++) glow[bin][k] = sum[bin][k] / sumA[bin];
            else
                memcpy(glow[bin], bin > 0 ? glow[bin - 1] : fill, sizeof(glow[bin]));
        }
        for (int bin = 0; bin < WORD_BINS && first >= 0; bin++) {
            if (bin < first) {
                memcpy(glow[bin], glow[first], sizeof(glow[bin]));
                glowA[bin] = glowA[first];
            } else if (bin > last) {
                memcpy(glow[bin], glow[last], sizeof(glow[bin]));
                glowA[bin] = 0.0f;
            } else if (!count[bin]) {
                memcpy(glow[bin], glow[bin - 1], sizeof(glow[bin]));
                glowA[bin] = glowA[bin - 1];
            }
        }
    }

    /* the sharp word */
    for (int Y = 0; Y < H; Y++)
        for (int X = 0; X < W; X++)
            inside[Y * W + X] = M[(size_t)Y * s_atlasW + X] >= 128;
    chamfer(distHD, inside, W, H);
    for (int Y = 0; Y < H; Y++) {
        for (int X = 0; X < W; X++) {
            float c = M[(size_t)Y * s_atlasW + X] / 255.0f;
            float o[3] = { fill[0], fill[1], fill[2] }, oA = 0.0f;
            if (e->outside == MENU_ART_OUTSIDE_GLOW) {
                float f = distHD[Y * W + X] / (float)S * 2.0f - 0.5f;  /* between bin centres */
                if (f < 0.0f) f = 0.0f;
                int b0 = (int)f;
                if (b0 >= WORD_BINS - 1) {
                    memcpy(o, glow[WORD_BINS - 1], sizeof(o));
                    oA = glowA[WORD_BINS - 1];
                } else {
                    float t = f - (float)b0;
                    for (int k = 0; k < 3; k++) o[k] = glow[b0][k] + (glow[b0 + 1][k] - glow[b0][k]) * t;
                    oA = glowA[b0] + (glowA[b0 + 1] - glowA[b0]) * t;
                }
            }
            float a = fillA * c + oA * (1.0f - c);
            float rgb[3];
            for (int k = 0; k < 3; k++) {
                float pre = fill[k] * fillA * c + o[k] * oA * (1.0f - c);
                rgb[k] = a > 0.002f ? pre / a : (fillA > 0.0f ? fill[k] : o[k]);
            }
            uint8 *px = &out[4 * ((size_t)Y * W + X)];
            px[0] = to_byte(rgb[0] + 0.5f); px[1] = to_byte(rgb[1] + 0.5f); px[2] = to_byte(rgb[2] + 0.5f);
            px[3] = to_byte(a * 255.0f + 0.5f);
        }
    }
    free(cover); free(letter); free(dist); free(inside); free(distHD);
    *pW = W; *pH = H;
    return out;
}

//-------------------------------------------------------------------------------------------------

uint8 *menu_art_make(const uint8 *pixels, int w, int h, const tColor *pal, int *pOutW, int *pOutH)
{
    if (!pixels || !pal || w <= 0 || h <= 0) return NULL;
    uint64 hash = fingerprint(pixels, w, h);
    const MenuArtEntry *e = NULL;
    for (int i = 0; i < MENU_ART_ENTRY_COUNT; i++) {
        if (menu_art_entries[i].hash == hash && menu_art_entries[i].w == w && menu_art_entries[i].h == h) {
            e = &menu_art_entries[i];
            break;
        }
    }
    if (!e) return NULL;
    RGBf lut[256];
    palette_rgb(pal, lut);
    switch (e->kind) {
        case MENU_ART_KIND_BACKGROUND: return make_background(pixels, w, h, lut, pOutW, pOutH);
        case MENU_ART_KIND_ICON:       return make_icon(pixels, w, h, lut, pOutW, pOutH);
        case MENU_ART_KIND_WORD:       return make_word(pixels, w, h, lut, e, pOutW, pOutH);
        default:                       return NULL;
    }
}

uint8 *menu_art_make_picture(const uint8 *pixels, int w, int h, const tColor *pal, int scale,
                             int *pOutW, int *pOutH)
{
    if (!pixels || !pal || w <= 0 || h <= 0 || scale < 1) return NULL;
    RGBf lut[256];
    palette_rgb(pal, lut);

    /* Edge-keeping smoothing: each pixel is a blend of its neighbours within
     * PIC_RADIUS, weighted by distance and by how close their colour is, so
     * the dither and colour steps melt away but edges (the trophy's thin
     * frame, the lettering) stay put. The colours are palette entries, so
     * the colour weights are one table. */
    static float range[256][256];
    for (int i = 0; i < 256; i++)
        for (int j = i; j < 256; j++) {
            float dr = lut[i][0] - lut[j][0], dg = lut[i][1] - lut[j][1], db = lut[i][2] - lut[j][2];
            range[i][j] = range[j][i] =
                expf(-(dr * dr + dg * dg + db * db) / (2.0f * PIC_RANGE_SIGMA * PIC_RANGE_SIGMA));
        }
    float space[2 * PIC_RADIUS + 1][2 * PIC_RADIUS + 1];
    for (int dy = -PIC_RADIUS; dy <= PIC_RADIUS; dy++)
        for (int dx = -PIC_RADIUS; dx <= PIC_RADIUS; dx++)
            space[dy + PIC_RADIUS][dx + PIC_RADIUS] =
                expf(-(float)(dx * dx + dy * dy) / (2.0f * PIC_SPACE_SIGMA * PIC_SPACE_SIGMA));

    int W = w * scale, H = h * scale;
    float *b = malloc(sizeof(float) * 3 * (size_t)w * h);
    float *wide = malloc(sizeof(float) * 3 * (size_t)W * h);
    uint8 *out = malloc((size_t)W * H * 4);
    Taps *tx = make_taps(w, scale), *ty = make_taps(h, scale);
    if (!b || !wide || !out || !tx || !ty) {
        free(b); free(wide); free(out); free(tx); free(ty);
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8 c0 = pixels[y * w + x];
            float s[3] = { 0, 0, 0 }, ws = 0.0f;
            for (int dy = -PIC_RADIUS; dy <= PIC_RADIUS; dy++) {
                int yy = y + dy;
                if (yy < 0 || yy >= h) continue;
                for (int dx = -PIC_RADIUS; dx <= PIC_RADIUS; dx++) {
                    int xx = x + dx;
                    if (xx < 0 || xx >= w) continue;
                    uint8 c = pixels[yy * w + xx];
                    float kw = space[dy + PIC_RADIUS][dx + PIC_RADIUS] * range[c0][c];
                    s[0] += kw * lut[c][0]; s[1] += kw * lut[c][1]; s[2] += kw * lut[c][2];
                    ws += kw;
                }
            }
            float *o = &b[3 * (y * w + x)];
            o[0] = s[0] / ws; o[1] = s[1] / ws; o[2] = s[2] / ws;
        }
    }
    /* scaled up (Catmull-Rom) across, then down, rounding with a little noise */
    for (int y = 0; y < h; y++)
        for (int X = 0; X < W; X++) {
            float *o = &wide[3 * ((size_t)y * W + X)];
            o[0] = o[1] = o[2] = 0.0f;
            for (int i = 0; i < 4; i++) {
                const float *c = &b[3 * (y * w + tx[X].src[i])];
                o[0] += tx[X].w[i] * c[0]; o[1] += tx[X].w[i] * c[1]; o[2] += tx[X].w[i] * c[2];
            }
        }
    for (int Y = 0; Y < H; Y++)
        for (int X = 0; X < W; X++) {
            float s[3] = { 0, 0, 0 };
            for (int j = 0; j < 4; j++) {
                const float *c = &wide[3 * ((size_t)ty[Y].src[j] * W + X)];
                s[0] += ty[Y].w[j] * c[0]; s[1] += ty[Y].w[j] * c[1]; s[2] += ty[Y].w[j] * c[2];
            }
            float n = noise((uint32)X, (uint32)Y);
            uint8 *o = &out[4 * ((size_t)Y * W + X)];
            o[0] = to_byte(s[0] + n); o[1] = to_byte(s[1] + n); o[2] = to_byte(s[2] + n);
            o[3] = 255;
        }
    free(b); free(wide); free(tx); free(ty);
    *pOutW = W; *pOutH = H;
    return out;
}
