# Cuts a drawing off its paper: floods the paper in from the image border (stopping at the ink line), drops grain
# specks and the paper rim, and saves an RGBA crop plus a _check.png on the hub's navy.
# Usage (repo root): python -I crow/tools/skull_cut.py crow/tools/pylib <drawing.jpg> crow/reference/mascot/crow-skull-LEFT.png
import sys
sys.path.insert(0, sys.argv[1])
import numpy as np
from PIL import Image, ImageFilter, ImageDraw
src, out = sys.argv[2], sys.argv[3]
im = Image.open(src).convert("RGB")
a = np.asarray(im, float)
lum = a.mean(-1)
# paper: bright and low-saturation. Flood the outside from the borders through paper-like pixels.
paper = (lum > 190) & (a.max(-1) - a.min(-1) < 30)
m = Image.fromarray(np.uint8(paper * 255))
# close tiny gaps in the ink outline so the flood can't leak inside
ink = Image.fromarray(np.uint8(~paper * 255)).filter(ImageFilter.MaxFilter(5))
walk = np.asarray(m, bool) & ~np.asarray(ink, bool)
h, w = walk.shape
# geodesic flood from the border (Pillow 13's floodfill is a no-op here)
out_ = np.zeros_like(walk); out_[0, :] = walk[0, :]; out_[-1, :] = walk[-1, :]; out_[:, 0] = walk[:, 0]; out_[:, -1] = walk[:, -1]
while True:
    prev = out_.sum()
    for _ in range(25):
        g = out_.copy()
        g[1:] |= out_[:-1]; g[:-1] |= out_[1:]; g[:, 1:] |= out_[:, :-1]; g[:, :-1] |= out_[:, 1:]
        out_ = g & walk
    if out_.sum() == prev: break
outside = out_
def mf(m, k, mx): return np.asarray(Image.fromarray(np.uint8(m * 255)).filter(ImageFilter.MaxFilter(k) if mx else ImageFilter.MinFilter(k)), bool)
inside = ~mf(outside, 5, True)                 # take back the band the ink dilation left: down to the ink line
inside = mf(mf(inside, 11, False), 11, True)   # opening: paper-grain specks gone
# paper-colored pixels hugging the edge (the rim) go too
band = inside & ~mf(inside, 9, False)
inside &= ~(band & paper)
alpha = Image.fromarray(np.uint8(inside * 255)).filter(ImageFilter.GaussianBlur(0.8))
rgba = im.convert("RGBA"); rgba.putalpha(alpha)
bb = alpha.point(lambda v: 255 if v > 40 else 0).getbbox()
rgba = rgba.crop(bb)
rgba.save(out)
print("bbox", bb, "size", rgba.size, "inside frac", inside.mean().round(3))
# check sheet: on the firmware's dark navy
bg = Image.new("RGBA", rgba.size, (8, 14, 30, 255)); bg.alpha_composite(rgba)
bg.convert("RGB").save(out.replace(".png", "_check.png"))
