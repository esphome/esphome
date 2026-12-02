"""probe_phases.py CAPTURE PHASES: heap/stack/alloc probe per phase (idle, one session, three sessions 5 min).

Prints per phase: allocations per second, free heap at the end, lowest free heap seen, largest block, min stack."""

import pathlib
import re
import sys


def hms(s):
    h, m, sec = s.split(":")
    return int(h) * 3600 + int(m) * 60 + int(sec)


cap, phases = sys.argv[1], sys.argv[2]
P = re.compile(
    r"\[(\d\d:\d\d:\d\d)\].*probe.*free=(\d+) min=(\d+) sysmin=(\d+) blk=(\d+) stack=(\d+) allocs=(\d+)"
)
rows = []
for line in (
    pathlib.Path(cap).read_text(encoding="utf-8", errors="replace").splitlines()
):
    m = P.search(line)
    if m:
        t = hms(m.group(1))
        rows.append((t, *map(int, m.groups()[1:])))
marks = {}
for line in (
    pathlib.Path(phases).read_text(encoding="utf-8", errors="replace").splitlines()
):
    t, name = line.split()
    marks[name] = hms(t)
boots = sum(
    1
    for line in pathlib.Path(cap)
    .read_text(encoding="utf-8", errors="replace")
    .splitlines()
    if "rst cause" in line or "ESP-ROM" in line or "rst:0x" in line
)
print(f"probe rows {len(rows)}, boot banners {boots}")
for ph in ("idle", "one", "three"):
    a, b = marks.get(f"{ph}-start"), marks.get(f"{ph}-end")
    if a is None or b is None:
        print(f"{ph:6s} no phase marks")
        continue
    rs = [r for r in rows if a <= r[0] <= b]
    if len(rs) < 2:
        print(f"{ph:6s} only {len(rs)} probe rows")
        continue
    dt = rs[-1][0] - rs[0][0]
    rate = (rs[-1][6] - rs[0][6]) / dt if dt else 0
    print(
        f"{ph:6s} allocs/s {rate:7.1f}  free_end {rs[-1][1]}  lowest_free {min(r[1] for r in rs)}"
        f"  min_tracked {rs[-1][2]}  sysmin {rs[-1][3]}  lowest_blk {min(r[4] for r in rs)}  stack_min {rs[-1][5]}"
    )
if rows:
    r = rows[-1]
    print(
        f"last   free {r[1]} min_tracked {r[2]} sysmin {r[3]} blk {r[4]} stack_min {r[5]}"
    )
