"""Bake the sharp menu words into PROJECTS/ROLLER/menu_art_hd.h.

With the "Sharp menu pictures" setting on, the GPU menu renderer replaces the
front end's 1995 pictures with sharp versions made from the player's own
copy when each picture loads (menu_art.c):

  * the purple background (FRONTEND.BM) is smoothed and scaled up,
  * the round icons, cup badges (OPTICON2, SELICONS, CUPICONS) and the
    menus' purple highlight (FONT2 block 48) are scaled up with crisp,
    smooth edges,
  * the painted words are redrawn from the letter shapes baked here: the
    headings and buttons (SELHEAD, SELEXIT: "option", "start" and so on) in
    Anton, the track and car names (TRKNAME, BONUSTRK, CARNAMES) and the small
    capitals in Archivo Narrow. The game colours them, and adds the glow, from
    the 1995 picture.

Each picture is recognised by a fingerprint (FNV-1a 64 of its width, height
and pixels), so other versions of the data simply keep the 1995 look. This
script needs the game's FATDATA folder to measure where each 1995 letter
sits; the header it writes holds only fingerprints and letters drawn from
the two fonts, nothing of the game's art.

Fonts were picked with overlay tests (each word stretched over the 1995
letters, scored by how much of them it covers): Anton covered 85% of the
headings (next best Teko Bold 81%), Archivo Narrow SemiBold 66% of the names
(Pathway Extreme 66%, Helvetica-like shapes decided it), Archivo Narrow Bold
69% of the small capitals.

Usage (from src): python tools/make_menu_art.py <FATDATA folder>
Anton and Archivo Narrow are under the SIL Open Font License 1.1
(tools/fonts/anton/OFL.txt, tools/fonts/archivonarrow/OFL.txt).
"""
import io
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "PROJECTS", "ROLLER", "menu_art_hd.h")
ANTON = (os.path.join(HERE, "fonts", "anton", "Anton-Regular.ttf"), None)
ARCHIVO_600 = (os.path.join(HERE, "fonts", "archivonarrow", "ArchivoNarrow-Variable.ttf"), [600])
ARCHIVO_700 = (os.path.join(HERE, "fonts", "archivonarrow", "ArchivoNarrow-Variable.ttf"), [700])

S = 6              # sharp pixels per 1995 pixel (menus are drawn about 5.4x at 4K)
SLIDE = 3          # each letter may slide this many 1995 pixels to sit on its old one
ATLAS_W = 2048

# kinds and word modes (must match menu_art.c)
KIND_BACKGROUND, KIND_ICON, KIND_WORD = 0, 1, 2
OUTSIDE_GLOW, OUTSIDE_CLEAR = 0, 1

HEADINGS = ["option", "car", "track", "players", "game type", "car p1", "car p2"]
SMALL = ["PRESS SPACE TO SWITCH PLAYERS", "PRESS SPACE TO SWITCH CUP"]
BUTTONS = ["select", "start", "exit", "start", "exit"]
TRACKS = ["Le Grande Royale", "Snake Pass", "Big Dippa", "Death Drop", "Tsunami Twister",
          "The Bridge", "Siamese", "Gateway", "The Reaper", "Free Fall", "The Crab",
          "Switchback", "Fly By", "The Coffin run", "Devils Hairpin", "Nemesis"]
CARS = ["Fouette 270zx", "511 GTi", "Errant V8 GT", "Celerity MKII", "Ninjato",
        "Spectre Turbo SE", "KLR 360", "Merkur GT"]
BONUS = ["Bonus %d" % i for i in range(1, 9)]

# (file, block, text, font, letter colour test, outside)
WORDS = (
    [("SELHEAD", i, t, ANTON, "white", OUTSIDE_CLEAR) for i, t in enumerate(HEADINGS)] +
    [("SELHEAD", 7 + i, t, ARCHIVO_700, "white", OUTSIDE_CLEAR) for i, t in enumerate(SMALL)] +
    [("SELEXIT", i, t, ANTON, "button", OUTSIDE_GLOW) for i, t in enumerate(BUTTONS)] +
    [("TRKNAME", i, t, ARCHIVO_600, "dark", OUTSIDE_CLEAR) for i, t in enumerate(TRACKS)] +
    [("BONUSTRK", i, t, ARCHIVO_600, "dark", OUTSIDE_CLEAR) for i, t in enumerate(BONUS)] +
    [("CARNAMES", i, t, ARCHIVO_600, "dark", OUTSIDE_CLEAR) for i, t in enumerate(CARS)]
)
ICONS = ["OPTICON2", "SELICONS", "CUPICONS"]
# single blocks drawn like icons: the menus' purple highlight is '~' in the
# plain menu font (block 48)
ICON_BLOCKS = [("FONT2", 48)]
BACKGROUNDS = ["FRONTEND"]


def unpack(data):
    """The game's compacted .BM format (port of loadcompactedfilepart)."""
    length = struct.unpack_from("<i", data, 0)[0]
    out = bytearray()
    i = 4
    while len(out) < length:
        c = data[i]; i += 1
        if c == 0:
            break
        if c & 128:
            if c & 64:
                if c & 32:
                    off = ((c & 31) << 8) + data[i] + 3; i += 1
                    n = data[i] + 5; i += 1
                else:
                    off = ((c & 3) << 8) + data[i] + 3; i += 1
                    n = ((c >> 2) & 7) + 4
                start = len(out) - off
                for k in range(n):
                    out.append(out[start + k])
            else:
                start = len(out) - (c & 63) - 3
                for k in range(3):
                    out.append(out[start + k])
        else:
            if c & 64:
                if c & 32:
                    if c & 16:
                        n = (c & 15) + 2
                        pair = bytes(out[-2:])
                        for _ in range(n):
                            out += pair
                    else:
                        n = (c & 15) + 3
                        out += bytes([out[-1]]) * n
                else:
                    if c & 16:
                        n = (c & 15) + 2
                        u = struct.unpack_from("<h", out, len(out) - 2)[0]
                        v = u - struct.unpack_from("<h", out, len(out) - 4)[0]
                        for _ in range(n):
                            u += v
                            out += struct.pack("<h", ((u + 32768) & 0xFFFF) - 32768)
                    else:
                        n = (c & 15) + 3
                        u = out[-1]
                        v = u - out[-2]
                        for _ in range(n):
                            u += v
                            out.append(u & 0xFF)
            else:
                n = c & 63
                out += data[i:i + n]; i += n
    return bytes(out[:length])


def fingerprint(w, h, pixels):
    """FNV-1a 64 over width, height (int32 little-endian) and the pixels."""
    hsh = 0xCBF29CE484222325
    for b in struct.pack("<ii", w, h) + bytes(pixels):
        hsh = ((hsh ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return hsh


class Data:
    def __init__(self, fatdata):
        self.dir = fatdata
        pal = self.read("FRONTEND.PAL")
        self.rgb = np.array([min(255, v * 255 // 63) for v in pal[:768]]).reshape(256, 3)
        self.cache = {}

    def read(self, name):
        for n in (name, name.lower()):
            p = os.path.join(self.dir, n)
            if os.path.exists(p):
                return open(p, "rb").read()
        raise FileNotFoundError(name)

    def file(self, name):
        if name not in self.cache:
            self.cache[name] = unpack(self.read(name + ".BM"))
        return self.cache[name]

    def blocks(self, name):
        d = self.file(name)
        n = struct.unpack_from("<i", d, 8)[0] // 12
        out = []
        for b in range(n):
            w, h, o = struct.unpack_from("<iii", d, b * 12)
            if w <= 0 or h <= 0 or w > 640 or h > 400:
                break
            out.append((w, h, np.frombuffer(d[o:o + w * h], np.uint8).reshape(h, w)))
        return out


def letter_mask(rgb, idx, test):
    c = rgb[idx]
    lum = c.mean(axis=2)
    sat = c.max(axis=2) - c.min(axis=2)
    white = (lum > 200) & (sat < 40)
    if test == "white":
        return white
    if test == "button":
        if white.sum() > 50:
            return white                       # selected: white letters
        m = idx == 0                           # see-through letters inside the glow
        h, w = m.shape
        outside = np.zeros_like(m)
        stack = [(y, x) for y in range(h) for x in (0, w - 1)] + \
                [(y, x) for x in range(w) for y in (0, h - 1)]
        while stack:
            y, x = stack.pop()
            if 0 <= y < h and 0 <= x < w and m[y, x] and not outside[y, x]:
                outside[y, x] = True
                stack += [(y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)]
        return drop_specks(m & ~outside)       # see-through specks in the glow aren't letters
    return (idx != 0) & (lum < 60)             # dark letters


def drop_specks(m, smallest=10):
    """m without its connected pieces of fewer than `smallest` pixels."""
    h, w = m.shape
    keep = np.zeros_like(m)
    seen = np.zeros_like(m)
    for y0 in range(h):
        for x0 in range(w):
            if not m[y0, x0] or seen[y0, x0]:
                continue
            piece, stack = [], [(y0, x0)]
            seen[y0, x0] = True
            while stack:
                y, x = stack.pop()
                piece.append((y, x))
                for yy, xx in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
                    if 0 <= yy < h and 0 <= xx < w and m[yy, xx] and not seen[yy, xx]:
                        seen[yy, xx] = True
                        stack.append((yy, xx))
            if len(piece) >= smallest:
                for y, x in piece:
                    keep[y, x] = True
    return keep


_fonts = {}


def font(spec, size):
    key = (spec[0], tuple(spec[1] or ()), size)
    if key not in _fonts:
        f = ImageFont.truetype(spec[0], size)
        if spec[1]:
            f.set_variation_by_axes(spec[1])
        _fonts[key] = f
    return _fonts[key]


def word_boxes(mask, nwords):
    """Ink box of each word: the columns split at the nwords-1 widest gaps."""
    cols = mask.any(axis=0)
    xs = np.nonzero(cols)[0]
    x0, x1 = xs.min(), xs.max() + 1
    gaps, x = [], x0
    while x < x1:
        if not cols[x]:
            g0 = x
            while x < x1 and not cols[x]:
                x += 1
            gaps.append((x - g0, g0, x))
        else:
            x += 1
    gaps = sorted(sorted(gaps, reverse=True)[:nwords - 1], key=lambda g: g[1])
    edges = [x0] + [v for g in gaps for v in (g[1], g[2])] + [x1]
    boxes = []
    for i in range(0, len(edges), 2):
        a, b = edges[i], edges[i + 1]
        ys = np.nonzero(mask[:, a:b].any(axis=1))[0]
        boxes.append((a, ys.min(), b, ys.max() + 1))
    return boxes


def fit_word(m, box, word, spec):
    """The word drawn S times the 1995 size, stretched to the old word's ink
    box, each letter slid sideways to cover its old letter best."""
    x0, y0, x1, y1 = box
    bw, bh = (x1 - x0) * S, (y1 - y0) * S
    l, t, r, b = font(spec, 240).getbbox(word)
    f = font(spec, max(4, int(round(240 * bh / (b - t)))))
    l, t, r, b = f.getbbox(word)
    pad = 8 * S
    W, H = (r - l) + 2 * pad, bh + 2 * pad
    layers, pen = [], 0.0
    for ch in word:
        im = Image.new("L", (W, H), 0)
        ImageDraw.Draw(im).text((pad - l + pen, pad - t), ch, font=f, fill=255)
        layers.append(np.array(im, np.float32) / 255)
        pen += f.getlength(ch)
    full = np.max(layers, axis=0)
    cols = np.nonzero(full.any(axis=0))[0]
    rows = np.nonzero(full.any(axis=1))[0]
    cx0, cx1, ry0, ry1 = cols.min(), cols.max() + 1, rows.min(), rows.max() + 1
    tw = bw
    letters = []
    for L in layers:
        im = Image.fromarray((L[ry0:ry1, cx0:cx1] * 255).astype(np.uint8)).resize((tw, bh), Image.LANCZOS)
        letters.append(np.array(im, np.float32) / 255)
    target = np.kron(m[y0:y1, x0:x1].astype(np.float32), np.ones((S, S), np.float32))
    offs = [0] * len(letters)

    def compose():
        out = np.zeros((bh, bw), np.float32)
        for a, o in zip(letters, offs):
            sa, da = max(0, -o), max(0, o)
            n = min(tw - sa, bw - da)
            if n > 0:
                np.maximum(out[:, da:da + n], a[:, sa:sa + n], out=out[:, da:da + n])
        return out

    def score(out):
        return np.minimum(out, target).sum() / max(1e-6, np.maximum(out, target).sum())

    if len(letters) > 1:
        for _ in range(2):
            for i in range(len(letters)):
                best, bo = -1.0, offs[i]
                for d in range(-SLIDE * S, SLIDE * S + 1, 2):
                    offs[i] = d
                    sc = score(compose())
                    if sc > best:
                        best, bo = sc, d
                offs[i] = bo
    return compose()


def word_mask(data, name, b, text, spec, test):
    w, h, idx = data.blocks(name)[b]
    m = letter_mask(data.rgb, idx, test)
    hd = np.zeros((h * S, w * S), np.float32)
    words = text.split(" ")
    for word, box in zip(words, word_boxes(m, len(words))):
        out = fit_word(m, box, word, spec)
        x0, y0, x1, y1 = box
        sl = hd[y0 * S:y1 * S, x0 * S:x1 * S]
        np.maximum(sl, out, out=sl)
    lo = hd.reshape(h, S, w, S).mean(axis=(1, 3))
    cover = np.minimum(lo, m).sum() / np.maximum(lo, m).sum()
    return w, h, idx, (hd * 255 + 0.5).astype(np.uint8), cover


def pack(images):
    """Shelf-pack (w, h) images into an ATLAS_W wide atlas; 2 px gaps."""
    order = sorted(range(len(images)), key=lambda i: -images[i].shape[0])
    pos, x, y, shelf = [None] * len(images), 0, 0, 0
    for i in order:
        h, w = images[i].shape
        if x + w > ATLAS_W:
            x, y, shelf = 0, y + shelf + 2, 0
        pos[i] = (x, y)
        x += w + 2
        shelf = max(shelf, h)
    atlas = np.zeros((y + shelf, ATLAS_W), np.uint8)
    for i, (x, y) in enumerate(pos):
        h, w = images[i].shape
        atlas[y:y + h, x:x + w] = images[i]
    return atlas, pos


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    data = Data(sys.argv[1])
    entries, images = [], []
    for name in BACKGROUNDS:
        px = data.file(name)[:640 * 400]
        entries.append((fingerprint(640, 400, px), 640, 400, KIND_BACKGROUND, 0, -1, name))
    for name in ICONS:
        for b, (w, h, idx) in enumerate(data.blocks(name)):
            entries.append((fingerprint(w, h, idx.tobytes()), w, h, KIND_ICON, 0, -1, "%s %d" % (name, b)))
    for name, b in ICON_BLOCKS:
        w, h, idx = data.blocks(name)[b]
        entries.append((fingerprint(w, h, idx.tobytes()), w, h, KIND_ICON, 0, -1, "%s %d" % (name, b)))
    for name, b, text, spec, test, outside in WORDS:
        w, h, idx, hd, cover = word_mask(data, name, b, text, spec, test)
        print("%-8s %2d %-30s covers %.0f%%" % (name, b, text, cover * 100))
        entries.append((fingerprint(w, h, idx.tobytes()), w, h, KIND_WORD, outside, len(images),
                        "%s %d \"%s\"" % (name, b, text)))
        images.append(hd)
    atlas, pos = pack(images)
    buf = io.BytesIO()
    Image.fromarray(atlas, "L").save(buf, "PNG", optimize=True)
    png = buf.getvalue()

    lines = [
        "/* Generated by tools/make_menu_art.py. Do not edit by hand.",
        " * The front end's painted words redrawn in Anton (Copyright 2020 The Anton",
        " * Project Authors) and Archivo Narrow (Copyright 2019 The Archivo Narrow",
        " * Project Authors), both SIL Open Font License 1.1 (tools/fonts/.../OFL.txt).",
        " * Fingerprints only of the 1995 pictures: none of the game's art is here. */",
        "#ifndef MENU_ART_HD_H",
        "#define MENU_ART_HD_H",
        "",
        "#define MENU_ART_HD_SCALE %d       /* sharp pixels per 1995 pixel (words, icons) */" % S,
        "#define MENU_ART_KIND_BACKGROUND %d" % KIND_BACKGROUND,
        "#define MENU_ART_KIND_ICON %d" % KIND_ICON,
        "#define MENU_ART_KIND_WORD %d" % KIND_WORD,
        "#define MENU_ART_OUTSIDE_GLOW %d    /* round the letters: the 1995 glow, by distance */" % OUTSIDE_GLOW,
        "#define MENU_ART_OUTSIDE_CLEAR %d   /* round the letters: see-through */" % OUTSIDE_CLEAR,
        "",
        "/* fingerprint (FNV-1a 64 of width, height and pixels), 1995 size, kind,",
        " * outside mode; words: letters' top-left in the atlas (size: S times the",
        " * picture's) */",
        "typedef struct { unsigned long long hash; short w, h; unsigned char kind, outside; short ax, ay; } MenuArtEntry;",
        "",
        "static const MenuArtEntry menu_art_entries[] = {",
    ]
    for hsh, w, h, kind, outside, img, label in entries:
        ax, ay = pos[img] if img >= 0 else (-1, -1)
        lines.append("    {0x%016XULL, %d, %d, %d, %d, %d, %d},   /* %s */" % (hsh, w, h, kind, outside, ax, ay, label))
    lines += ["};", "#define MENU_ART_ENTRY_COUNT %d" % len(entries), "",
              "/* %dx%d grey PNG: the letters' coverage, 255 = letter */" % (atlas.shape[1], atlas.shape[0]),
              "static const unsigned char menu_art_png[] = {"]
    for i in range(0, len(png), 24):
        lines.append("    " + ",".join("0x%02x" % v for v in png[i:i + 24]) + ",")
    lines += ["};", "static const unsigned int menu_art_png_size = %d;" % len(png), "", "#endif", ""]
    open(OUT, "w", newline="\n").write("\n".join(lines))
    print("Wrote %s: %d entries, %dx%d atlas, %d byte PNG" % (OUT, len(entries), atlas.shape[1], atlas.shape[0], len(png)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
