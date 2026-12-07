"""pgan.py CAP: per phase, the silences between played batches on the USB speaker (PGAP lines: ms/frames of the
batch after the gap)."""

import pathlib
import re
import sys

rows = []
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := re.search(r"PHASE (\S+) t=", line):
            rows.append((m[1], []))
        elif rows and (m := re.search(r"PGAP ([\d.]+) ms before (\d+) frames", line)):
            rows[-1][1].append(f"{float(m[1]):.1f}/{m[2]}")
for name, gaps in rows:
    if name != "end":
        print(f"{name:12s} {' '.join(gaps) or '-'}")
