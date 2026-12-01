import pathlib
import re
import statistics
import sys

for f in sys.argv[1:]:
    d = {}
    for line in (
        pathlib.Path(f).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        m = re.search(r"BENCH run=(\d+) fan=(\w) cyc_per=(\d+)\.(\d+)", line)
        if m:
            d.setdefault(m[2], []).append(int(m[3]) + int(m[4]) / 100)
    for k, v in sorted(d.items()):
        print(
            f"{f} {k} n={len(v)} mean={statistics.mean(v):.1f} med={statistics.median(v):.1f} min={min(v):.1f} sd={statistics.pstdev(v):.2f}"
        )
    print(
        f,
        [
            line.strip()[-45:]
            for line in pathlib.Path(f)
            .read_text(encoding="utf-8", errors="replace")
            .splitlines()
            if "BENCH done" in line
        ],
    )
