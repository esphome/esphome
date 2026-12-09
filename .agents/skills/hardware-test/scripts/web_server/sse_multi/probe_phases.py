"""probe_phases.py CAPTURE PHASES: heap/stack/alloc probe per phase (idle, one session, three sessions 5 min).

Prints per phase: allocations per second, free heap at the end, lowest free heap seen, largest block, min stack."""

import pathlib
import re
import sys


def hms(s, first=[]):  # noqa: B006 - an hour before the first stamp is after midnight
    h, m, sec = s.split(":")
    t = int(h) * 3600 + int(m) * 60 + int(sec)
    first[:] = first or [t]
    return t + 86400 if t < first[0] - 3600 else t


cap, phases = sys.argv[1], sys.argv[2]
P = re.compile(
    r"\[(\d\d:\d\d:\d\d)\].*probe.*free=(\d+) min=(\d+) sysmin=(\d+) blk=(\d+) stack=(\d+) allocs=(\d+)"
)
rows, miss, rises = [], [], 0  # rises: min_tracked went up, only after a reset
text = pathlib.Path(cap).read_text(encoding="utf-8", errors="replace").splitlines()
for line in text:
    m = P.search(line)
    if m:
        rows.append((hms(m.group(1)), *map(int, m.groups()[1:])))
        rises += len(rows) > 1 and rows[-1][2] > rows[-2][2]  # a reset
marks = {}
for line in (
    pathlib.Path(phases).read_text(encoding="utf-8", errors="replace").splitlines()
):
    t, name = line.split()
    marks[name] = hms(t)
# the capture's own --reset is the first boot; the ESP8266 ROM banner is unreadable at 115200, so also count setup
banners = sum("rst cause" in line or "rst:0x" in line for line in text)
boots = max(banners, sum("Running through setup()" in line for line in text))
print(f"probe rows {len(rows)}, boot banners {boots}")
for ph in ("idle", "one", "three"):
    a, b = marks.get(f"{ph}-start"), marks.get(f"{ph}-end")
    if a is None or b is None:
        print(f"{ph:6s} no phase marks")
        miss.append(ph)
        continue
    rs = [r for r in rows if a <= r[0] <= b]
    if len(rs) < 2:
        print(f"{ph:6s} only {len(rs)} probe rows")
        miss.append(ph)
        continue
    dt = rs[-1][0] - rs[0][0]
    rate = (rs[-1][6] - rs[0][6]) / dt if dt else 0
    # no heap hooks: allocs not measured
    rate = float("nan") if rs[-1][6] == 0xFFFFFFFF else rate
    print(
        f"{ph:6s} allocs/s {rate:7.1f}  free_end {rs[-1][1]}  lowest_free {min(r[1] for r in rs)}"
        f"  min_tracked {rs[-1][2]}  sysmin {rs[-1][3]}  lowest_blk {min(r[4] for r in rs)}  stack_min {rs[-1][5]}"
    )
if rows:
    r = rows[-1]
    print(
        f"last   free {r[1]} min_tracked {r[2]} sysmin {r[3]} blk {r[4]} stack_min {r[5]}"
    )
if miss or boots > 1 or rises:
    sys.exit(f"probe rows missing for {miss}; {boots} boots, {rises} resets")
