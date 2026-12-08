# Crow

The crow graphics for the Murder hub (Freenove ESP32-S3 Display 4.0").

**In use (2026-12-07): the crow skull.** The owner's pencil crow skull (Gemini art), beak to the left, in
`reference/mascot/` (`crow-skull-gemini.jpg` as drawn, `crow-skull-LEFT.png` cut from its paper by `tools/skull_cut.py`).
`tools/crow_export.py` turns it into `source/main/crow_art.h`, which is in git, so every build gets the skull.
The earlier crow (Pixabay #9437300) was taken out ahead of the public release; the notes below describe how it was made.

Earlier: crow head **A** (Pixabay #9437300), with the red outline recolored hacker green `#00FF41` and the eye left red.
It's drawn in the **Scope** style: radar rings and a rotating sweep centered on the crow. When the beam crosses his back,
the outline flashes and throws an echo ring.

- Boot splash: full brightness, shown for 5 s.
- Node grid page: very faint behind the cards, with the green outline faded further.

## Folders

| Folder | What's in it |
|---|---|
| `reference/` | Candidate art with licenses in `SOURCES.txt`. **Only `SOURCES.txt` is in git**: the images are third-party and can't be redistributed as-is, so download them from the links there. `mascot/` holds the aggressive mascot-style heads (A–E) and `mascot-contact-sheet.png`. |
| `previews/` | The three background options (1 Echo, 2 Scope, 3 Contour) as animated GIFs and stills, plus `options-sheet.png`. **2 Scope was chosen.** |
| `tools/` | `crow_bg.py` renders the previews. `crow_export.py` writes the firmware art file. `pylib/` holds Pillow and NumPy for both. |

## Changing the art on the board

1. Edit `tools/crow_bg.py`. The recolor, size and placement are at the top.
2. From the repo root, run `python -I crow/tools/crow_export.py` (Python 3 with Pillow and NumPy).
   This rewrites `source/main/crow_art.h`.
3. Rebuild and flash the firmware (see `releases/<date>/FLASH.txt`).

If `tools/pylib` is ever lost, restore it with:
`python -m pip install --target crow/tools/pylib pillow numpy`

## License note

Art A is under the Pixabay Content License. It's fine as on-screen device art, but it **can't be used as a logo,
trademark or business name** (for example, a Kickstarter brand mark). For a brand, draw an original crow.

## 2026-12-07: dark crow
The board now uses "Shadow, faint edge": black face, burning red eye that lights the feathers, faint dark edge in
place of the green outline. It's the `EVIL = True` block in `tools/crow_bg.py`; set it to False and re-run
`tools/crow_export.py` to get the green mascot back. Options considered: `previews/evil-sheet.png` (A Glare,
B Trail, C Shadow) and `previews/evil-D-sheet.png` (no outline vs. faint edge, the faint edge was picked).

## 2026-12-07 later: gold beak, 8-bit
- Gold upper beak (polygon mask in the EVIL block). `WORN` weathering exists but is off (user preferred clean).
- `PIXEL = 4`: 4 px blocks, a 14-color retro palette, a one-block outline; he moves a block up-left to stay
  centered. `PIXEL = 0` = smooth. Options: `previews/pixel-sheet.png` (4 px picked), `previews/beak-sheet.png` (gold).
