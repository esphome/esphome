"""gapan.py CAP PHASE [MIN_MS]: track-to-track gaps on the USB speaker inside PHASE, from the silences between played
batches (PGAP and PRESUME lines: the time from one batch's last frame to the next batch's first). Silences shorter
than MIN_MS (default 50) are batch jitter, not track gaps."""

import pathlib
import re
import statistics
import sys

ph = sys.argv[2]
min_ms = float(sys.argv[3]) if len(sys.argv) > 3 else 50.0
inph, gaps = False, []
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := re.search(r"PHASE (\S+) t=", line):
            inph = m[1] == ph
        elif (
            inph
            and (m := re.search(r"(?:PGAP|PRESUME after) ([\d.]+) ms", line))
            and float(m[1]) >= min_ms
        ):
            gaps.append(float(m[1]))
if gaps:
    print(
        f"{sys.argv[1]} {ph}: n={len(gaps)} median={statistics.median(gaps):.0f} ms "
        f"min={min(gaps):.0f} max={max(gaps):.0f}"
    )
else:
    print("none")
