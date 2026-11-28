"""Bake the modern race HUD letters into PROJECTS/ROLLER/hud_font_hd.h.

With the "Modern menu font" setting on, the GPU race HUD draws these in place
of the 1995 HUD pictures and letters. Each 1995 glyph is replaced by one of
these, stretched to the 1995 glyph's own ink box, so every HUD element keeps
its place and size; the styles (fills and black outlines) are baked in here.

Sets (fonts chosen from the font mock-ups):
  0 CHROME   Teko 600: the big position and lap digits, chrome with an outline
  1 SPEED    Anton: the speed digits, white with an outline
  2 GEARNUM  Big Shoulders Display 800: gear R, N, 1-6, red with an outline
  3 WORD     the words: P = POS (Teko 600, red), L = LAP, G = GEAR (grey),
             m = mph, k = km/h (Big Shoulders Display 800, red)
  4 BIG      Oswald SemiBold: the big zooming messages (FONT3), chrome with a
             thick outline (Anton's lighter sister, picked by comparison)
  5 MINI     Martian Mono 800, width 75: the tiny text (MINITEXT), white (its
             black cells stay from the 1995 picture)
  6 SMALL    Saira Extra Condensed ExtraBold: the small text (FONT6), white,
             with its lower-case y as Y (the 1995 font's Y has that shape);
             tinted at run time where the game recolours it
  7 SKULL    the kill skull, the same drawing as the results screens' skull
             (make_menu_font.render_skull) in its four white layers: 's'
             outline, 'b' crossbones, 'S' skull, 'h' shading, tinted at run
             time with the 1995 kill icon's own colours
  Sets 5 and 6 have no baked outline: they are stretched a lot sideways, which
  would thicken a baked outline at the sides, so the game draws their outline
  itself, the same thickness all round.

Usage: python tools/make_hud_font.py   (run from src; needs Pillow)
All fonts are under the SIL Open Font License 1.1 (OFL.txt beside each one in
tools/fonts).
"""
import io, os
from make_menu_font import render_skull
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.join(HERE, "fonts")
OUT = os.path.join(HERE, "..", "PROJECTS", "ROLLER", "hud_font_hd.h")
TEKO = (os.path.join(FONTS, "teko", "Teko-Variable.ttf"), [600])
BSD = (os.path.join(FONTS, "bigshouldersdisplay", "BigShouldersDisplay-Variable.ttf"), [800])
ANTON = (os.path.join(FONTS, "anton", "Anton-Regular.ttf"), None)
MONO = (os.path.join(FONTS, "martianmono", "MartianMono-Variable.ttf"), [800, 75])
OSWALD = (os.path.join(FONTS, "oswald", "Oswald-SemiBold.ttf"), None)
SAIRA = (os.path.join(FONTS, "sairaextracondensed", "SairaExtraCondensed-ExtraBold.ttf"), None)
MARGIN = 8
ATLAS_W = 2048

# Vertical fills, top to bottom: (position 0-1, (r, g, b)).
CHROME = [(0.0, (112, 112, 120)), (0.48, (255, 255, 255)), (0.62, (226, 226, 232)), (1.0, (92, 92, 100))]
RED = [(0.0, (255, 70, 50)), (0.5, (222, 0, 0)), (1.0, (150, 0, 0))]
WHITE_SHADED = [(0.0, (255, 255, 255)), (0.65, (244, 244, 248)), (1.0, (196, 196, 206))]
GREY = [(0.0, (206, 206, 212)), (1.0, (132, 132, 140))]
WHITE = [(0.0, (255, 255, 255)), (1.0, (255, 255, 255))]

TEXT = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:;!?'\"-()/%&+=#*"
DRAW_AS = {"0": "O"}   # as in the menus: the 1995 zero is plain, Martian Mono's has a dot

# (set, font, cap height, outline, fill, [(code, text), ...])
SETS = [
    (0, TEKO, 96, 6, CHROME, [(c, c) for c in "0123456789"]),
    (1, ANTON, 96, 6, WHITE_SHADED, [(c, c) for c in "0123456789"]),
    (2, BSD, 96, 6, RED, [(c, c) for c in "RN123456"]),
    (3, None, 96, 6, None, [("P", "POS"), ("L", "LAP"), ("G", "GEAR"), ("m", "mph"), ("k", "km/h")]),
    (4, OSWALD, 96, 9, CHROME, [(c, c) for c in TEXT]),
    (5, MONO, 64, 0, WHITE, [(c, DRAW_AS.get(c, c)) for c in TEXT]),
    (6, SAIRA, 64, 0, WHITE, [(c, "y" if c == "Y" else c) for c in TEXT]),
]
WORD_STYLE = {"P": (TEKO, RED), "L": (BSD, RED), "G": (BSD, GREY), "m": (BSD, RED), "k": (BSD, RED)}


def make_font(spec, cap):
    path, axes = spec
    size = 100.0
    for _ in range(6):
        f = ImageFont.truetype(path, round(size))
        if axes:
            f.set_variation_by_axes(axes)
        box = f.getmask("H").getbbox()
        size = size * cap / (box[3] - box[1])
    f = ImageFont.truetype(path, round(size))
    if axes:
        f.set_variation_by_axes(axes)
    return f


def fill_rows(stops, top, bottom, height):
    """One colour per row: the fill runs over the letter's own height."""
    rows = []
    span = max(1, bottom - top)
    for y in range(height):
        t = min(1.0, max(0.0, (y - top) / span))
        for (p0, c0), (p1, c1) in zip(stops, stops[1:]):
            if t <= p1:
                k = 0.0 if p1 == p0 else (t - p0) / (p1 - p0)
                rows.append(tuple(round(a + (b - a) * k) for a, b in zip(c0, c1)))
                break
    return rows


def render_bar(font, outline, stops):
    """A plain I for the tiny text: an upright as wide as the font's own
    strokes, capital high. Martian Mono's I has slab serifs, which look wrong
    squeezed into the 1995 tiny font's 1-pixel I."""
    m = font.getmask("H")
    w, h = m.size
    row = [m.getpixel((x, h // 4)) for x in range(w)]  # above the crossbar
    xs = [x for x, v in enumerate(row) if v > 127]
    stem = 1
    while xs and xs[0] + stem < w and row[xs[0] + stem] > 127:
        stem += 1
    box = font.getmask("H").getbbox()
    cap = box[3] - box[1]
    rows = fill_rows(stops, 0, cap, cap)
    face = Image.new("RGB", (stem, cap))
    face.putdata([rows[y] for y in range(cap) for _ in range(stem)])
    out = Image.new("RGBA", (stem, cap), (0, 0, 0, 0))
    out.paste(face, (0, 0))
    return out


def render(font, text, outline, stops):
    """The styled glyph, cropped to its ink (outline included), as RGBA."""
    pad = outline + 4
    w = int(font.getlength(text)) + 4 * pad + 200
    h = int(font.size * 2) + 2 * pad
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).text((2 * pad, pad), text, font=font, fill=255)
    box = mask.getbbox()
    rows = fill_rows(stops, box[1], box[3], h)
    face = Image.new("RGB", (w, h))
    face.putdata([rows[y] for y in range(h) for _ in range(w)])
    if outline:
        grown = mask.filter(ImageFilter.MaxFilter(2 * outline + 1)).filter(ImageFilter.GaussianBlur(0.7))
        out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        out.paste(Image.new("RGBA", (w, h), (0, 0, 0, 255)), (0, 0), grown)
        out.paste(face, (0, 0), mask)
        alpha = grown
    else:
        out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        out.paste(face, (0, 0), mask)
        alpha = mask
    box = alpha.getbbox()
    return out.crop(box)


def main():
    cells = []
    for set_id, spec, cap, outline, stops, items in SETS:
        font = make_font(spec, cap) if spec else None
        for code, text in items:
            if set_id == 3:
                wspec, wstops = WORD_STYLE[code]
                cells.append((set_id, code, render(make_font(wspec, cap), text, outline, wstops)))
            else:
                if set_id == 5 and code == "I":
                    cells.append((set_id, code, render_bar(font, outline, stops)))
                else:
                    cells.append((set_id, code, render(font, text, outline, stops)))
    for code, (mask, _box) in render_skull().items():   # white, see-through where the layer isn't
        layer = Image.new("RGBA", mask.size, (255, 255, 255, 0))
        layer.putalpha(mask)
        cells.append((7, code, layer))
    x = y = row_h = 0
    placed = []
    for set_id, code, im in cells:
        cw, ch = im.width + 2 * MARGIN, im.height + 2 * MARGIN
        if x + cw > ATLAS_W:
            x, y, row_h = 0, y + row_h, 0
        placed.append((set_id, code, im, x + MARGIN, y + MARGIN))
        x += cw
        row_h = max(row_h, ch)
    atlas = Image.new("RGBA", (ATLAS_W, y + row_h), (0, 0, 0, 0))
    for set_id, code, im, ax, ay in placed:
        atlas.paste(im, (ax, ay))
    buf = io.BytesIO()
    atlas.save(buf, "PNG", optimize=True)
    png = buf.getvalue()

    L = ["/* Generated by tools/make_hud_font.py. Do not edit by hand.",
         " * Fonts under the SIL Open Font License 1.1 (OFL.txt in tools/fonts):",
         " * Teko, Big Shoulders Display, Anton, Oswald, Saira Extra Condensed,",
         " * Martian Mono. */",
         "#ifndef HUD_FONT_HD_H", "#define HUD_FONT_HD_H", "",
         "#define HUD_FONT_HD_MARGIN %d   /* clear border round each glyph */" % MARGIN,
         "#define HUD_FONT_HD_CHROME 0   /* big position and lap digits */",
         "#define HUD_FONT_HD_SPEED 1    /* speed digits */",
         "#define HUD_FONT_HD_GEARNUM 2  /* gear R, N, 1-6 */",
         "#define HUD_FONT_HD_WORD 3     /* P POS, L LAP, G GEAR, m mph, k km/h */",
         "#define HUD_FONT_HD_BIG 4      /* zooming messages (FONT3) */",
         "#define HUD_FONT_HD_MINI 5     /* tiny text (MINITEXT) */",
         "#define HUD_FONT_HD_SMALL 6    /* small text (FONT6) */",
         "#define HUD_FONT_HD_SKULL 7    /* kill skull layers: s outline, b bones, S skull, h shading */",
         "#define HUD_FONT_HD_SETS 8",
         "/* How far each set's outline (and its soft edge) reaches past the letter",
         " * face, in atlas pixels: face-fitted glyphs put their face on the 1995 face. */",
         "static const short hud_font_hd_outline[HUD_FONT_HD_SETS] = {%s};"
         % ", ".join([str(o + 1 if o else 0) for _, _, _, o, _, _ in SETS] + ["0"]), "",
         "/* set, code; ax, ay, w, h: the glyph's ink (outline included) in the atlas. */",
         "typedef struct { unsigned char set; char code; short ax, ay, w, h; } HudFontHDGlyph;", "",
         "static const HudFontHDGlyph hud_font_hd_glyphs[] = {"]
    for set_id, code, im, ax, ay in placed:
        c = {"'": "'\\''", '"': "'\"'"}.get(code, "'%s'" % code)
        L.append("    {%d, %s, %d, %d, %d, %d}," % (set_id, c, ax, ay, im.width, im.height))
    L.append("};")
    L.append("#define HUD_FONT_HD_GLYPH_COUNT %d" % len(placed))
    L.append("")
    L.append("/* %dx%d RGBA PNG */" % atlas.size)
    L.append("static const unsigned char hud_font_hd_png[] = {")
    for i in range(0, len(png), 20):
        L.append("    " + ", ".join("0x%02x" % b for b in png[i:i + 20]) + ",")
    L.append("};")
    L.append("static const unsigned int hud_font_hd_png_size = %d;" % len(png))
    L.append("")
    L.append("#endif")
    with open(OUT, "w", newline="\n") as fh:
        fh.write("\n".join(L) + "\n")
    atlas.save(os.path.join(os.environ.get("TEMP", "."), "hud_font_hd_preview.png"))
    print("glyphs %d, atlas %dx%d, png %d bytes -> %s" % (len(placed), atlas.width, atlas.height, len(png), OUT))


main()
