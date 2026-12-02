"""an.py CAP DRV: per phase counts from the serial capture, phases split by the driver's PHASE lines (same clock)."""

from collections import Counter
import itertools
from pathlib import Path
import re
import sys


def lines(path: str) -> list[str]:
    return Path(path).read_text(encoding="utf-8", errors="replace").splitlines()


phases = [
    (m.group(1), m.group(3) or "DONE")
    for line in lines(sys.argv[2])
    if (m := re.match(r"=== (\d\d:\d\d:\d\d) (PHASE (.*)|DONE)", line))
]
ev = [
    (m.group(1), m.group(2))
    for line in lines(sys.argv[1])
    if (m := re.match(r"\[(\d\d:\d\d:\d\d)\](.*)", line))
]
crash = [
    t for _, t in ev if re.search(r"Guru|abort\(|Backtrace|panic|rst:0x|Rebooting", t)
]
print(f"boots={sum('BOOTMARK' in t for _, t in ev)} crash_lines={len(crash)}")
for (t0, name), (t1, _) in itertools.pairwise(phases):
    says, dets = [], []  # (device ms, word)
    c = Counter()
    for _, x in (e for e in ev if t0 <= e[0] < t1):
        if m := re.search(r"SAY (\w+) t=(\d+)", x):
            says.append((int(m.group(2)), m.group(1)))
        if m := re.search(r"DETECTED '(.*)' t=(\d+)", x):
            dets.append((int(m.group(2)), m.group(1)))
        if "REENABLE" in x:
            c["early" if " EARLY " in x else "full" if " full " in x else "none"] += 1
        if "UNLOADED" in x:
            c["unl"] += 1
            c["pend"] += "pending_score=1" in x
            if (m := re.search(r" step=(\d+)", x)) and int(m.group(1)) % 3:
                c["partial"] += 1
    hit, unexplained, lat = {}, [], []  # hit: the last detection per spoken word
    for dt, w in dets:
        if src := [s for s in says if 0 <= dt - s[0] <= 2500]:
            hit[src[-1]] = w
            lat.append(dt - src[-1][0])
        else:
            unexplained.append((dt, w))
    lat_s = f"{min(lat)}..{max(lat)}" if lat else "-"
    print(
        f"--- {name}: says={dict(Counter(w for _, w in says))} detected_by_word={dict(Counter((s[1], w) for s, w in hit.items()))}"
        f" unexplained={unexplained} lat_ms={lat_s} unloads={c['unl']} pending_after_unload={c['pend']}"
        f" partial_stride_kept={c['partial']} reenable full={c['full']} early={c['early']} none={c['none']}"
    )
if heap := [x.split("HEAP")[1] for _, x in ev if "HEAP" in x]:
    print("heap first:", heap[0])
    print("heap last: ", heap[-1])
