"""mkimg.py WWW: c<i>.png 48x48 noise with a pure colour in the top left 4x4 (one per 0/128/255 RGB triple), a 160x120
big.png, and colors.json mapping each file to its colour so oidrive.py can tell which image is shown."""

import itertools
import json
from pathlib import Path
import random
import sys

from PIL import Image

out = Path(sys.argv[1])
out.mkdir(exist_ok=True)
rnd = random.Random(1)
idx = {}


def make(name: str, w: int, h: int, col: tuple[int, int, int]) -> None:
    im = Image.new("RGB", (w, h))
    im.putdata([tuple(rnd.randrange(256) for _ in range(3)) for _ in range(w * h)])
    for x, y in itertools.product(range(4), repeat=2):
        im.putpixel((x, y), col)
    im.save(out / name, "PNG")
    idx[name] = col


for i, col in enumerate(itertools.product((0, 128, 255), repeat=3)):
    make(f"c{i}.png", 48, 48, col)
make("big.png", 160, 120, (64, 64, 64))
(out / "colors.json").write_text(json.dumps(idx))
