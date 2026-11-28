"""HD cloud tiles for gentex 8 to 12 from free CC0 clouds.

The clouds are "Clouds with Transparency" by WickedInsignia (OpenGameArt,
CC0, fx_cloudalphas.zip): ten clouds rendered in Blender at 2048 px. Unlike
the game's own art they're free to share, so tiles made from them could ship
with FAT3D.

They were made as grey mist for atmospherics, so on a blue sky they look
grey and faint. This keeps their shape and lighting but recolours them: the
grey level becomes sunlight (white where lit, soft blue-grey in shadow) and
the alpha is scaled up so each cloud's thickest part is nearly opaque. Each
is shrunk into a 256 px tile with a clear border so the cloud quads show no
edges.

Usage: python make_cc0_clouds.py <unzipped folder> <out gentex folder>
"""
import os
import sys
import numpy as np
from PIL import Image

SIZE = 256          # HD tile size (4x the original 64)
FIT = 0.98          # cloud's share of the tile, leaving a clear border

# Game cloud tile -> CC0 cloud, matched by shape: 8 is a long streak with
# pieces, 9 a cluster, 10 two blobs, 11 one big cloud, 12 small and thin. The
# scattered-puffs cloud (05) broke into dots at a distance, so 12 uses 01.
PICKS = {8: 9, 9: 6, 10: 10, 11: 3, 12: 1}

LIT = np.array([1.00, 1.00, 1.00], dtype=np.float32)
SHADE = np.array([0.66, 0.71, 0.82], dtype=np.float32)


def make_tile(path):
    a = np.asarray(Image.open(path).convert("RGBA"), dtype=np.float32) / 255.0
    grey, alpha = a[..., 0], a[..., 3]
    inside = alpha > 0.05
    lo, hi = np.percentile(grey[inside], 2), np.percentile(grey[inside], 98)
    light = np.clip((grey - lo) / max(hi - lo, 1e-3), 0.0, 1.0) ** 0.7
    rgb = SHADE + (LIT - SHADE) * light[..., None]
    alpha = np.clip(alpha / max(np.percentile(alpha[inside], 99.5), 1e-3), 0.0, 1.0)
    alpha = 0.95 * alpha ** 1.15   # soft edges: thin parts stay see-through
    out = np.dstack([rgb, alpha])
    im = Image.fromarray((out * 255 + 0.5).astype(np.uint8), "RGBA")
    inner = int(SIZE * FIT)
    im = im.resize((inner, inner), Image.LANCZOS)
    tile = Image.new("RGBA", (SIZE, SIZE), (255, 255, 255, 0))
    off = (SIZE - inner) // 2
    tile.alpha_composite(im, (off, off))
    return tile


def main():
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    for tile_idx, cloud in PICKS.items():
        tile = make_tile(os.path.join(src, "FX_CloudAlpha%02d.png" % cloud))
        tile.save(os.path.join(dst, "%03d.png" % tile_idx))
        print("gentex %03d <- FX_CloudAlpha%02d" % (tile_idx, cloud))


if __name__ == "__main__":
    main()
