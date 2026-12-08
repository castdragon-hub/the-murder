import os; CROW = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import sys, math
sys.path.insert(0, os.path.join(CROW, 'tools', 'pylib'))
import numpy as np
from PIL import Image, ImageFilter, ImageDraw, ImageFont

# The owner's crow skull (Gemini art, 2026-12-07), cut from its paper by skull_cut (see crow/README.md).
SRC = os.path.join(CROW, 'reference', 'mascot', 'crow-skull-LEFT.png')
OUT = os.path.join(CROW, 'previews')
W, H = 320, 480
FRAMES = 30
CYAN = np.array([0, 229, 255], float)
MAG = np.array([255, 46, 214], float)
RED = np.array([255, 40, 40], float)

# ── crow, scaled into the screen, facing left; his back is the right side ──
crow = Image.open(SRC).convert("RGBA")
# Red outline → hacker green. Only red near the silhouette's edge: the eye (deep inside) stays red.
_a = np.asarray(crow, float)
_interior = np.asarray(crow.getchannel("A").filter(ImageFilter.MinFilter(41)), float) > 128
_red = (_a[..., 0] > 90) & (_a[..., 0] > 1.8 * _a[..., 1]) & (_a[..., 0] > 1.8 * _a[..., 2])
_hh, _ww = _red.shape
_eye = np.zeros_like(_red); _eye[int(_hh * 0.18):int(_hh * 0.40), int(_ww * 0.08):int(_ww * 0.36)] = True
_sel = _red & ~(_eye & _interior)          # every red bit except the eye
_lum = np.clip(_a[..., 0] / 255.0 * 1.3, 0, 1)
for _c, _v in enumerate((0, 255, 65)):
    _a[..., _c] = np.where(_sel, _v * _lum, _a[..., _c])
crow = Image.fromarray(np.uint8(_a), "RGBA")
crow = crow.crop(crow.getchannel("A").point(lambda a: 255 if a > 40 else 0).getbbox())
ch = 270
crow = crow.resize((round(crow.width * ch / crow.height), ch), Image.LANCZOS)
cw = crow.width

# ── "Shadow, faint edge" (chosen 2026-12-07): the face sunk into black, the green outline turned to a faint dark
# edge, and a burning eye that lights the feathers around it red. EVIL = False gives back the green mascot.
EVIL = False   # the old crow's red-eye / gold-beak treatment: not for the skull
if EVIL:
    _o = np.asarray(crow, float).copy()
    _R, _G, _B, _A = _o[..., 0], _o[..., 1], _o[..., 2], _o[..., 3]
    _redm = (_R > 120) & (_R > 2 * _G) & (_A > 100)
    _grn = (_G > 120) & (_G > 1.6 * _R)
    _gry = ~_redm & ~_grn & (_A > 0)
    _h, _w = _A.shape
    _YY, _XX = np.mgrid[0:_h, 0:_w].astype(float)
    _ys, _xs = np.nonzero(_redm)
    _ex, _ey = _xs.mean(), _ys.mean()
    _d = np.hypot(_XX - _ex, _YY - _ey)
    _lum = _o[..., :3].mean(-1, keepdims=True)
    _o[..., :3] = np.where(_gry[..., None], _lum * 0.6 * np.array([0.95, 0.95, 1.08]), _o[..., :3])
    _lit = np.clip(1 - _d / 55, 0, 1) ** 2
    _o[..., :3] = np.where(_gry[..., None], _o[..., :3] * 0.35 + _lit[..., None] * np.array([150, 10, 10]) * (_lum / 255 + 0.25), _o[..., :3])
    _o[..., :3] = np.where(_redm[..., None], np.array([255, 25, 15]), _o[..., :3])
    _o[..., :3] = np.where((_redm & (_d < 4.5))[..., None], np.array([255, 200, 120]), _o[..., :3])
    _o[..., :3] = np.where(_grn[..., None], np.array([26, 34, 44]), _o[..., :3])
    # Gold upper beak (2026-12-07), the art's shading kept, edges eased into the black.
    _op = (_A > 200) & ~_grn
    _pm = Image.new("L", (_w, _h), 0)
    ImageDraw.Draw(_pm).polygon([(2, 96), (30, 95), (44, 100), (46, 122), (36, 131), (14, 167), (3, 150)], fill=255)
    _beak = (np.asarray(_pm) > 0) & _op
    _wt = np.asarray(Image.fromarray(np.uint8(_beak * 255)).filter(ImageFilter.GaussianBlur(1.2)), float) / 255
    _wt = np.where(_op, np.clip(_wt * 1.5, 0, 1), 0)[..., None]
    _sh = (np.clip(_lum / 80, 0, 1) * 0.55 + 0.45)
    _o[..., :3] = _o[..., :3] * (1 - _wt) + np.array([215, 165, 40]) * _sh * _wt
    _glow = np.asarray(Image.fromarray(np.uint8(_redm * 255), "L").filter(ImageFilter.GaussianBlur(6)), float) / 255 * 2.2
    _o[..., :3] += np.clip(_glow, 0, 1.3)[..., None] * np.array([230, 20, 10]) * (_A[..., None] > 0)
    _o[..., :3] += np.clip(_glow - 0.15, 0, 1)[..., None] * np.array([200, 30, 15]) * 0.6
    crow = Image.fromarray(np.uint8(np.clip(_o, 0, 255)), "RGBA")

# ── Worn / weathered (2026-12-07): blotchy grime, scratches, cracks, chipped edges, tarnished beak. The eye keeps
# its glow. Seeded, so every export comes out the same. WORN = False gives the clean version.
WORN = False
if WORN:
    _rng = np.random.default_rng(7)
    _o = np.asarray(crow, float).copy()
    _h, _w = _o.shape[:2]
    _A = _o[..., 3]
    def _noise(scale):
        n = _rng.random((_h // scale + 3, _w // scale + 3))
        im = Image.fromarray(np.uint8(n * 255)).resize(((_w // scale + 3) * scale, (_h // scale + 3) * scale), Image.BICUBIC)
        return np.asarray(im, float)[:_h, :_w] / 255
    _R, _G, _B = _o[..., 0], _o[..., 1], _o[..., 2]
    _YY2, _XX2 = np.mgrid[0:_h, 0:_w]
    _eye = (np.hypot(_XX2 - _ex, _YY2 - _ey) < 16) & (_R > 120)   # the eye and its hot core
    _keep = ~_eye[..., None]
    # tarnish: pull colors toward a dull brown-grey (the gold beak goes old brass)
    _l = _o[..., :3].mean(-1, keepdims=True)
    _o[..., :3] = np.where(_keep, _o[..., :3] * 0.6 + _l * np.array([1.05, 0.95, 0.8]) * 0.4, _o[..., :3])
    # grime: big blotches, mid mottling, fine grain
    _gr = 0.5 * _noise(28) + 0.3 * _noise(9) + 0.2 * _noise(3)
    _o[..., :3] = np.where(_keep, _o[..., :3] * (0.45 + 0.75 * _gr)[..., None], _o[..., :3])
    # scratches (light) and cracks (dark)
    _sc = Image.new("L", (_w, _h), 0); _d = ImageDraw.Draw(_sc)
    for _ in range(38):
        x0, y0 = _rng.uniform(0, _w), _rng.uniform(0, _h)
        ang, ln = _rng.uniform(-0.9, 0.9) + (np.pi if _rng.random() < 0.5 else 0), _rng.uniform(8, 40)
        _d.line((x0, y0, x0 + ln * np.cos(ang), y0 + ln * np.sin(ang)), fill=int(_rng.uniform(60, 150)), width=1)
    _cr = Image.new("L", (_w, _h), 0); _d = ImageDraw.Draw(_cr)
    for _ in range(7):
        x, y = _rng.uniform(20, _w - 20), _rng.uniform(20, _h - 20)
        ang = _rng.uniform(0, 2 * np.pi)
        pts = [(x, y)]
        for _k in range(int(_rng.integers(4, 9))):
            ang += _rng.uniform(-0.8, 0.8); x += 5 * np.cos(ang); y += 5 * np.sin(ang); pts.append((x, y))
        _d.line(pts, fill=200, width=1)
    _scv = np.asarray(_sc, float)[..., None] / 255
    _crv = np.asarray(_cr, float)[..., None] / 255
    _o[..., :3] = np.where(_keep, _o[..., :3] + _scv * 70, _o[..., :3])
    _o[..., :3] = np.where(_keep, _o[..., :3] * (1 - _crv * 0.85), _o[..., :3])
    # dust specks and pits
    _sp = _rng.random((_h, _w))[..., None]
    _o[..., :3] = np.where(_keep & (_sp > 0.994), _o[..., :3] + 18, _o[..., :3])
    _o[..., :3] = np.where(_keep & (_sp < 0.02), _o[..., :3] * 0.5, _o[..., :3])
    # chipped edges: bites out of the silhouette near its rim
    _inner = np.asarray(Image.fromarray(np.uint8(_A)).filter(ImageFilter.MinFilter(7)), float)
    _rim = (_A > 0) & (_inner < 200)
    _chip = _rim & (_noise(5) > 0.68) & ~_eye
    _o[..., 3] = np.where(_chip, 0, _A)
    crow = Image.fromarray(np.uint8(np.clip(_o, 0, 255)), "RGBA")

ox, oy = 34, 112

# ── 8-bit (2026-12-07): 4 px blocks, a small retro palette, a one-block outline. PIXEL = 0 gives the smooth crow.
# The outline grows him a block on every side, so he moves up-left a block to stay centered on the radar.
PIXEL = 0   # smooth: the pencil shading is the point
if PIXEL:
    _PAL = np.array([[0, 0, 0], [18, 18, 22], [34, 34, 40], [56, 56, 66], [84, 94, 108], [120, 130, 145],
                     [110, 72, 20], [170, 120, 30], [220, 170, 50], [255, 220, 120],
                     [120, 10, 10], [200, 20, 20], [255, 60, 40], [255, 200, 120]], float)
    _b = PIXEL
    _pad = Image.new("RGBA", (crow.width + 2 * _b, crow.height + 2 * _b)); _pad.paste(crow, (_b, _b))
    _w, _h = _pad.size
    _sm = np.asarray(_pad.resize((_w // _b, _h // _b), Image.BOX), float)
    _rgb, _al = _sm[..., :3], _sm[..., 3]
    _q = _PAL[((_rgb[..., None, :] - _PAL[None, None]) ** 2).sum(-1).argmin(-1)]
    _m = _al > 100
    _ring = np.zeros_like(_m)
    for _dy, _dx in ((1, 0), (-1, 0), (0, 1), (0, -1)): _ring |= np.roll(np.roll(_m, _dy, 0), _dx, 1)
    _ring &= ~_m
    _q = np.where(_ring[..., None], np.array([96, 108, 124], float), _q)
    _px = np.dstack([_q, np.where(_m | _ring, 255, 0)]).astype(np.uint8)
    crow = Image.fromarray(_px, "RGBA").resize((_w // _b * _b, _h // _b * _b), Image.NEAREST)
    cw, ch = crow.width, crow.height
    ox, oy = ox - _b, oy - _b
mask = np.zeros((H, W), bool)
mask[oy:oy + ch, ox:ox + cw] = np.array(crow.getchannel("A")) > 110
crow_layer = Image.new("RGBA", (W, H))
crow_layer.paste(crow, (ox, oy))

er = mask.copy()
for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
    er &= np.roll(np.roll(mask, dy, 0), dx, 1)
edge = mask & ~er
ys, xs = np.nonzero(edge)
cx = ox + cw * 0.5
back = xs > ox + cw * 0.42                      # the right part of the outline: crown, nape, back feathers
bpts = np.stack([ys[back], xs[back]], 1)[::2].astype(float)

# distance from every pixel to the back outline
YY, XX = np.mgrid[0:H, 0:W].astype(float)
dist = np.empty((H, W))
for r0 in range(0, H, 24):
    py = YY[r0:r0 + 24].reshape(-1, 1); px = XX[r0:r0 + 24].reshape(-1, 1)
    d2 = (py - bpts[:, 0]) ** 2 + (px - bpts[:, 1]) ** 2
    dist[r0:r0 + 24] = np.sqrt(d2.min(1)).reshape(-1, W)
outside = ~mask
side = np.clip((XX - (ox + cw * 0.30)) / 60.0, 0, 1)   # echoes live behind him, fading toward the beak

# ── background: the firmware's navy→black gradient with the HUD dot grid ──
navy = np.array([8, 18, 34], float)
g = (1 - YY / H)[..., None]
BG = navy * g
for y in range(8, H, 16):
    for x in range(8, W, 16):
        BG[y, x] += np.array([44, 58, 78]) * 0.55

def glow(I, rad=3.0, amt=1.4):
    im = Image.fromarray(np.uint8(np.clip(I, 0, 1) * 255), "L").filter(ImageFilter.GaussianBlur(rad))
    return np.asarray(im, float) / 255 * amt

def compose(layers, rim=None):
    img = BG.copy()
    for I, col in layers:
        img += I[..., None] * col
    base = Image.fromarray(np.uint8(np.clip(img, 0, 255)), "RGB").convert("RGBA")
    base.alpha_composite(crow_layer)
    if rim is not None:   # the outline lighting up where the radar bounces off it
        arr = np.asarray(base, float)[..., :3]
        for I, col in rim:
            arr += I[..., None] * col
        base = Image.fromarray(np.uint8(np.clip(arr, 0, 255)), "RGB").convert("RGBA")
    return base.convert("RGB")

def ring(d, center, width):
    return np.exp(-((d - center) ** 2) / (2 * width ** 2))

back_edge = np.zeros((H, W), bool); back_edge[ys[back], xs[back]] = True
edge_soft = glow(back_edge.astype(float), 1.2, 3.0)

# ── 1 ECHO: sonar rings peeling off his back ──
def echo(t):
    P = 30.0
    u = (dist - t * P) % P
    rings = np.exp(-(np.minimum(u, P - u) ** 2) / (2 * 1.5 ** 2))
    amp = np.exp(-dist / 95) * side * outside
    I = rings * amp
    ping = 0.5 + 0.5 * math.cos(2 * math.pi * t)           # the back flashes as each ring leaves it
    return compose([(I * 0.9, CYAN), (glow(I, 4, 1.0) * 0.6, CYAN)],
                   rim=[(edge_soft * (0.35 + 0.65 * ping), CYAN)])

# ── 2 SCOPE: a rotating sweep; the back lights up and throws an echo as it passes ──
SC = (cx + 6, oy + ch * 0.48)
ang = np.arctan2(YY - SC[1], XX - SC[0])
rr = np.hypot(XX - SC[0], YY - SC[1])
scope_static = np.zeros((H, W))
for R in (60, 110, 160, 210, 260):
    scope_static += ring(rr, R, 0.7) * 0.35
scope_static += (np.abs(XX - SC[0]) < 0.6) * 0.15 + (np.abs(YY - SC[1]) < 0.6) * 0.15
def scope(t):
    a = -math.pi + 2 * math.pi * t
    delta = (a - ang) % (2 * math.pi)
    trail = np.exp(-delta / 0.55) * (rr < 280)
    lead = np.exp(-(np.minimum(delta, 2 * math.pi - delta) ** 2) / (2 * 0.012 ** 2)) * (rr < 280)
    hit = trail * outside
    # the bounce: two contour rings off the back, only where the sweep has just been
    bounce = (ring(dist, 6 + 30 * (delta / 1.2).clip(0, 1), 1.6)) * np.exp(-delta / 0.5) * side * outside
    return compose([(scope_static, CYAN), (hit * 0.28, CYAN), (lead * 0.8, CYAN), (bounce * 0.9, CYAN),
                    (glow(bounce, 3, 0.8), CYAN)],
                   rim=[(edge_soft * np.exp(-delta / 0.45) * 1.2, CYAN)])

# ── 3 CONTOUR: his back's outline repeated outward like a topo map, a pulse rippling through ──
def contour(t):
    P = 11.0
    u = dist % P
    lines = np.exp(-(np.minimum(u, P - u) ** 2) / (2 * 0.6 ** 2)) * np.exp(-dist / 120) * side * outside
    front = t * 230
    pulse = ring(dist, front, 14) * side * outside
    col_mix = np.clip(dist / 200, 0, 1)[..., None]
    tint = CYAN * (1 - col_mix) + MAG * col_mix
    img_lines = lines * (0.22 + 1.1 * pulse)
    return compose_contour(img_lines, tint, t)

def compose_contour(I, tint, t):
    img = BG + I[..., None] * tint + glow(I, 3, 0.7)[..., None] * tint * 0.6
    base = Image.fromarray(np.uint8(np.clip(img, 0, 255)), "RGB").convert("RGBA")
    base.alpha_composite(crow_layer)
    arr = np.asarray(base, float)[..., :3] + edge_soft[..., None] * CYAN * (0.5 + 0.5 * math.cos(2 * math.pi * t))
    return Image.fromarray(np.uint8(np.clip(arr, 0, 255)), "RGB")

import os
os.makedirs(OUT, exist_ok=True)
opts = [("1-echo", echo), ("2-scope", scope), ("3-contour", contour)]
stills = []
for name, fn in opts:
    frames = [fn(i / FRAMES) for i in range(FRAMES)]
    frames[0].save(os.path.join(OUT, f"{name}.gif"), save_all=True, append_images=frames[1:], duration=70, loop=0)
    frames[FRAMES // 3].save(os.path.join(OUT, f"{name}.png"))
    stills.append((name, frames[FRAMES // 3]))
    print("wrote", name)

# side-by-side sheet at 1.5x
S = 1.5
sw, sh = int(W * S), int(H * S)
sheet = Image.new("RGB", (3 * sw + 4 * 20, sh + 70), (30, 30, 34))
d = ImageDraw.Draw(sheet)
try: font = ImageFont.truetype("segoeuib.ttf", 26)
except Exception: font = ImageFont.load_default()
for i, (name, im) in enumerate(stills):
    x = 20 + i * (sw + 20)
    sheet.paste(im.resize((sw, sh), Image.LANCZOS), (x, 20))
    d.text((x, sh + 30), name.upper().replace("-", "  "), fill=(230, 230, 230), font=font)
sheet.save(os.path.join(OUT, "options-sheet.png"))
print("sheet done")
