"""bench.py CAP...: per BENCH series (cover and pattern, or fan) the mean, median, min, max and spread of cyc_per."""

import pathlib
import re
import statistics
import sys

for f in sys.argv[1:]:
    d: dict[str, list[float]] = {}
    done = []
    for line in (
        pathlib.Path(f).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        if m := re.search(r"BENCH run=\d+ (.+?) cyc_per=(\d+\.\d+)", line):
            d.setdefault(m[1], []).append(float(m[2]))
        elif "BENCH done" in line:
            done.append(line.strip()[-45:])
    for k, v in sorted(d.items()):
        print(
            f"{f} {k} n={len(v)} mean={statistics.mean(v):.1f} med={statistics.median(v):.1f} "
            f"min={min(v):.1f} max={max(v):.1f} sd={statistics.pstdev(v):.2f}"
        )
    print(f, done)
