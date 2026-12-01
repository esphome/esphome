import pathlib
import re
import statistics
import sys

for f in sys.argv[1:]:
    d = {}
    for line in (
        pathlib.Path(f).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        m = re.search(
            r"BENCH run=(\d+) cover=(\w) pat=(\w+) cyc_per=(\d+)\.(\d+)", line
        )
        if m:
            d.setdefault((m[2], m[3]), []).append(int(m[4]) + int(m[5]) / 100)
    for k, v in sorted(d.items()):
        print(
            f"{f} {k[0]} {k[1]} n={len(v)} mean={statistics.mean(v):.1f} min={min(v):.1f} max={max(v):.1f} sd={statistics.pstdev(v):.2f}"
        )
    print(
        f,
        [
            line.strip()[-40:]
            for line in pathlib.Path(f)
            .read_text(encoding="utf-8", errors="replace")
            .splitlines()
            if "BENCH done" in line
        ],
    )
