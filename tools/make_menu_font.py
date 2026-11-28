"""Bake the modern menu font (Martian Mono) into PROJECTS/ROLLER/menu_font_hd.h.

The GPU menu renderer draws these letters in place of the 1995 menu fonts when
the "Modern menu font" setting is on. Each letter is drawn white with soft
(anti-aliased) edges; the game tints it with the text colour and fits it to
the original font's capital height, baseline and line width.

Three sets share one atlas:
  0  narrow core   for the plain menu font (font1: menu lists, names, tables)
  1  wide core     for the big outlined font (font2: headings, options)
  2  wide outline  set 1 grown by OUTLINE pixels, drawn black under it
  3  bold narrow   for the big condensed fonts (font4, font5: championship
                   over, race round-up), laid out a line at a time
  4  pictures      the results titles as whole words in Oswald ('0' to '4'),
                   and the results skull in three layers drawn one on another:
                   's' outline, 'b' crossbones, 'S' skull, 'h' its shading (tinted with
                   the 1995 icon's own colours)

Usage: python tools/make_menu_font.py   (run from src; needs Pillow)
Martian Mono is under the SIL Open Font License 1.1: tools/fonts/martianmono/OFL.txt
"""
import io, os
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
TTF = os.path.join(HERE, "fonts", "martianmono", "MartianMono-Variable.ttf")
OUT = os.path.join(HERE, "..", "PROJECTS", "ROLLER", "menu_font_hd.h")
NARROW = [500, 75]        # weight 500 (Medium), width 75 (narrowest), chosen from mock-ups
WIDE = [600, 112]         # the big outlined font is wide and bold
BOLD = [700, 75]          # the big condensed fonts are bold and narrow
CAP = 64                  # height of a capital H in atlas pixels
OUTLINE = 4               # outline in atlas pixels: about 1 original pixel on the big font
MARGIN = 8                # clear border round each letter, so filtering and mipmaps stay clean
ATLAS_W = 2048
# The 1995 fonts are all capitals and some ASCII codes hold special symbols,
# so only letters, digits and plain punctuation are replaced.
CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:;!?'\"-()/%&+=#*"
# Set 4: the results screens' painted titles (tabtext.bm blocks 0-4), as
# whole words in Oswald Regular (stretched wide it matches the 1995 strokes;
# heavier weights come out too bold); the game stretches each to the 1995 title's
# letters. Code '0' + block number.
TITLE_TTF = os.path.join(HERE, "fonts", "oswald", "Oswald-Regular.ttf")
TITLES = ["RACE RESULTS", "CHAMPIONSHIP", "TEAM TABLE", "LAP RECORDS", "TIME TRIALS"]
# The font's zero has a dot in it; the original's is plain, so 0 uses the O.
DRAW_AS = {"0": "O"}


def make_font(axes):
    size = 100
    for _ in range(6):
        f = ImageFont.truetype(TTF, size)
        f.set_variation_by_axes(axes)
        box = f.getmask("H").getbbox()
        size = size * CAP / (box[3] - box[1])
    f = ImageFont.truetype(TTF, round(size * 4) / 4)
    f.set_variation_by_axes(axes)
    return f


def stem_width(f):
    """Width of the H's left upright, in pixels."""
    m = f.getmask("H")
    w, h = m.size
    row = [m.getpixel((x, h // 4)) for x in range(w)]  # above the crossbar
    xs = [x for x, v in enumerate(row) if v > 127]
    if not xs:
        return max(2, CAP // 6)
    n = 1
    while xs[0] + n < w and row[xs[0] + n] > 127:
        n += 1
    return n


def render_bar_i(f):
    """A plain I: an upright as wide as the font's own strokes, capital high,
    centred in the advance. Martian Mono's I has slab serifs, which look
    wrong squeezed into the 1995 font's narrow I."""
    stem = stem_width(f)
    adv = advance(f)
    x0 = (adv - stem) // 2
    im = Image.new("L", (stem, CAP), 255)
    return im, (x0, -CAP, x0 + stem, 0)


def render_title(f, text):
    """A whole title word, cropped to its ink; its box has the bottom on the
    baseline (the game stretches it to the 1995 title's letters)."""
    im = Image.new("L", (int(f.getlength(text)) + 200, 300), 0)
    ImageDraw.Draw(im).text((50, 50), text, font=f, fill=255)
    x0, y0, x1, y1 = im.getbbox()
    ink = im.crop((x0, y0, x1, y1))
    return ink, (0, -ink.height, ink.width, 0)


SKULL_W, SKULL_H = 144, 120   # the skull's three layers, the 1995 icon's shape (about 6:5)
SKULL_WIDEN = 1.25             # the skull 25% wider than drawn, nearer the 1995 icon's square head


def render_skull():
    """The results skull and crossbones, drawn from shapes (no font, no
    download), in four layers with the same box that the game stacks in the
    1995 icon's place: 's' a dark outline round everything, 'b' the crossed
    bones, 'S' the skull (eye sockets, nose and the gaps between the teeth cut
    out, so the outline shows through) and 'h' its shading. Drawn like a real
    skull rather than a cartoon: a domed head narrowing at the temples, wide
    cheekbones, a narrow jaw, angled sockets under a heavy brow, a pointed nose
    cavity, two rows of teeth and long bones with knuckled ends."""
    k = 5                                     # drawn 5x larger, then scaled down smooth
    W, H = SKULL_W * k, SKULL_H * k
    f = W / 360.0
    def s(*v):
        return [round(a * f) for a in v]
    def sk(*v):                               # the skull itself, drawn wider (like the 1995 icon's)
        return [round((180 + (a - 180) * SKULL_WIDEN if i % 2 == 0 else a) * f) for i, a in enumerate(v)]
    def layer():
        im = Image.new("L", (W, H), 0)
        return im, ImageDraw.Draw(im)
    def minus(a, b):
        return Image.composite(Image.new("L", (W, H), 0), a, b)

    skull, d = layer()
    d.ellipse(sk(100, 8, 260, 150), fill=255)                    # the dome
    d.polygon(sk(104, 92, 256, 92, 262, 142, 246, 170, 222, 186,
                138, 186, 114, 170, 98, 142), fill=255)         # cheekbones
    d.polygon(sk(136, 180, 224, 180, 220, 204, 140, 204), fill=255)   # upper teeth
    d.polygon(sk(140, 210, 220, 210, 214, 232, 196, 242, 164, 242, 146, 232), fill=255)   # jaw
    temples, t = layer()
    t.ellipse(sk(74, 120, 112, 176), fill=255)                   # hollow temples
    t.ellipse(sk(248, 120, 286, 176), fill=255)
    skull = minus(skull, temples)

    holes, h = layer()
    h.polygon(sk(116, 96, 170, 110, 172, 132, 160, 150, 132, 150, 118, 136), fill=255)   # sockets, brow angled in
    h.polygon(sk(244, 96, 190, 110, 188, 132, 200, 150, 228, 150, 242, 136), fill=255)
    h.polygon(sk(180, 142, 170, 172, 177, 178, 180, 175, 183, 178, 190, 172), fill=255)  # nose
    h.rectangle(sk(136, 204, 224, 210), fill=255)                # between the rows of teeth
    for x in (152, 166, 180, 194, 208):                         # between the teeth
        h.rectangle(sk(x - 2, 184, x + 2, 204), fill=255)
        h.rectangle(sk(x - 2, 210, x + 2, 228), fill=255)
    face = minus(skull, holes)

    # Shading: down the right side and under the brow and cheekbones.
    shade, sh = layer()
    sh.ellipse(sk(196, 20, 300, 190), fill=255)
    sh.polygon(sk(106, 150, 254, 150, 246, 172, 222, 188, 138, 188, 114, 172), fill=255)
    sh.polygon(sk(140, 220, 220, 220, 214, 232, 196, 242, 164, 242, 146, 232), fill=255)
    lit, li = layer()
    li.ellipse(sk(118, 18, 236, 92), fill=255)                   # the lit top of the dome stays light
    shade = minus(shade, lit)
    shade = Image.composite(shade, Image.new("L", (W, H), 0), face)
    shade = shade.filter(ImageFilter.GaussianBlur(6 * f))
    shade = Image.composite(shade, Image.new("L", (W, H), 0), face)

    bones, b = layer()
    for (x0, y0, x1, y1) in ((58, 176, 302, 268), (302, 176, 58, 268)):
        b.line(s(x0, y0, x1, y1), fill=255, width=round(18 * f))
        for (cx, cy, dx, dy) in ((x0, y0, x1 - x0, y1 - y0), (x1, y1, x0 - x1, y0 - y1)):
            ln = (dx * dx + dy * dy) ** 0.5
            ux, uy = dx / ln, dy / ln
            px, py = -uy, ux
            for sgn in (1, -1):                                 # two knuckles at each end
                ex, ey = cx + px * 11 * sgn - ux * 2, cy + py * 11 * sgn - uy * 2
                b.ellipse(s(ex - 13, ey - 13, ex + 13, ey + 13), fill=255)
    gap = skull.filter(ImageFilter.MaxFilter(2 * round(7 * f) + 1))
    bones = minus(bones, gap)                                   # a dark gap round the skull

    both = Image.new("L", (W, H), 0)
    both.paste(255, mask=skull)
    both.paste(255, mask=bones)
    outline = both.filter(ImageFilter.MaxFilter(2 * round(9 * f) + 1))

    out = {}
    for code, im in (("s", outline), ("b", bones), ("S", face), ("h", shade)):
        im = im.resize((SKULL_W, SKULL_H), Image.LANCZOS)
        out[code] = (im, (0, -SKULL_H, SKULL_W, 0))
    return out


def render(f, ch, grow=0):
    """Letter image cropped to its ink, plus the ink box in pen/baseline coords."""
    W = H = CAP * 3
    ox, base = CAP, CAP * 2
    im = Image.new("L", (W, H), 0)
    ImageDraw.Draw(im).text((ox, base), DRAW_AS.get(ch, ch), font=f, fill=255, anchor="ls")
    if grow:
        # Outline: grow the letter by `grow` pixels (square, like the 1995
        # font's one-pixel outline), softened a touch so it filters cleanly.
        im = im.filter(ImageFilter.MaxFilter(2 * grow + 1))
        im = im.filter(ImageFilter.GaussianBlur(0.6))
    x0, y0, x1, y1 = im.getbbox()
    return im.crop((x0, y0, x1, y1)), (x0 - ox, y0 - base, x1 - ox, y1 - base)


def advance(f):
    return round(f.getlength("H"))


def main():
    narrow, wide, bold = make_font(NARROW), make_font(WIDE), make_font(BOLD)
    sets = [(0, narrow, 0), (1, wide, 0), (2, wide, OUTLINE), (3, bold, 0)]
    cells, x, y, row_h = [], 0, 0, 0
    items = [(var, f, grow, ch) for var, f, grow in sets for ch in CHARS]
    title_font = ImageFont.truetype(TITLE_TTF, 100)
    items += [(4, title_font, 0, str(i)) for i in range(len(TITLES))]
    skull = render_skull()
    items += [(4, None, 0, code) for code in ("s", "b", "S", "h")]
    for var, f, grow, ch in items:
        if var == 4 and ch in skull:
            ink, box = skull[ch]
        elif var == 4:
            ink, box = render_title(f, TITLES[int(ch)])
        elif var == 0 and ch == "I":
            ink, box = render_bar_i(f)
        else:
            ink, box = render(f, ch, grow)
        cw, chh = ink.width + 2 * MARGIN, ink.height + 2 * MARGIN
        if x + cw > ATLAS_W:
            x, y, row_h = 0, y + row_h, 0
        cells.append((var, ch, ink, box, x, y))
        x += cw
        row_h = max(row_h, chh)
    atlas_h = y + row_h
    alpha = Image.new("L", (ATLAS_W, atlas_h), 0)
    glyphs = []
    for var, ch, ink, box, ax, ay in cells:
        alpha.paste(ink, (ax + MARGIN, ay + MARGIN))
        glyphs.append((var, ch, ax + MARGIN, ay + MARGIN) + box)
    # White everywhere (so filtering never darkens the edges), shape in alpha.
    la = Image.merge("LA", (Image.new("L", alpha.size, 255), alpha))
    buf = io.BytesIO()
    la.save(buf, "PNG", optimize=True)
    png = buf.getvalue()

    L = ["/* Generated by tools/make_menu_font.py from Martian Mono. Do not edit by hand.",
         " * Martian Mono: Copyright 2021 The Martian Mono Project Authors, SIL Open Font",
         " * License 1.1 (tools/fonts/martianmono/OFL.txt). */",
         "#ifndef MENU_FONT_HD_H", "#define MENU_FONT_HD_H", "",
         "#define MENU_FONT_HD_CAP %d       /* capital H height, atlas pixels */" % CAP,
         "#define MENU_FONT_HD_MARGIN %d     /* clear border round each letter */" % MARGIN,
         "#define MENU_FONT_HD_OUTLINE %d    /* outline thickness of set 2 */" % OUTLINE,
         "#define MENU_FONT_HD_NARROW 0     /* weight %d, width %d: plain menu font */" % tuple(NARROW),
         "#define MENU_FONT_HD_WIDE 1       /* weight %d, width %d: big outlined font */" % tuple(WIDE),
         "#define MENU_FONT_HD_WIDE_OUTLINE 2",
         "#define MENU_FONT_HD_BOLD 3       /* weight %d, width %d: big condensed fonts */" % tuple(BOLD),
         "#define MENU_FONT_HD_TITLE 4      /* results titles, whole words: code '0' + tabtext block */",
         "#define MENU_FONT_HD_SETS 5",
         "static const short menu_font_hd_advance[MENU_FONT_HD_SETS] = {%d, %d, %d, %d, 0};"
         % (advance(narrow), advance(wide), advance(wide), advance(bold)), "",
         "/* set, character; ax, ay: top-left of the ink in the atlas (the margin is",
         " * round it); x0, y0, x1, y1: the ink box from the pen position and baseline",
         " * (y down). */",
         "typedef struct { unsigned char set; char ch; short ax, ay, x0, y0, x1, y1; } MenuFontHDGlyph;", "",
         "static const MenuFontHDGlyph menu_font_hd_glyphs[] = {"]
    for var, ch, ax, ay, x0, y0, x1, y1 in glyphs:
        c = "'\\''" if ch == "'" else "'%s'" % ch   # CHARS has no backslash
        L.append("    {%d, %s, %d, %d, %d, %d, %d, %d}," % (var, c, ax, ay, x0, y0, x1, y1))
    L.append("};")
    L.append("#define MENU_FONT_HD_GLYPH_COUNT %d" % len(glyphs))
    L.append("")
    L.append("/* %dx%d grey+alpha PNG */" % (ATLAS_W, atlas_h))
    L.append("static const unsigned char menu_font_hd_png[] = {")
    for i in range(0, len(png), 20):
        L.append("    " + ", ".join("0x%02x" % b for b in png[i:i + 20]) + ",")
    L.append("};")
    L.append("static const unsigned int menu_font_hd_png_size = %d;" % len(png))
    L.append("")
    L.append("#endif")
    with open(OUT, "w", newline="\n") as fh:
        fh.write("\n".join(L) + "\n")
    la.save(os.path.join(os.environ.get("TEMP", "."), "menu_font_hd_preview.png"))
    print("glyphs %d, atlas %dx%d, png %d bytes -> %s" % (len(glyphs), ATLAS_W, atlas_h, len(png), OUT))


if __name__ == "__main__":   # make_hud_font.py imports render_skull
    main()
