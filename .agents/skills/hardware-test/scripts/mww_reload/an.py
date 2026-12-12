"""an.py CAP DRV: per phase counts from the serial capture, phases split by the driver's PHASE lines (same clock)."""

from collections import Counter
import itertools
from pathlib import Path
import re
import sys


def lines(path: str) -> list[str]:
    return Path(path).read_text(encoding="utf-8", errors="replace").splitlines()


phases = [
    (m.group(1), m.group(3) or m.group(2), m.group(3) is None)
    for line in lines(sys.argv[2])
    if (m := re.match(r"=== (\d\d:\d\d:\d\d) (PHASE (.*)|DONE|FAILED .*)", line))
]
ev = [
    (m.group(1), m.group(2))
    for line in lines(sys.argv[1])
    if (m := re.match(r"\[(\d\d:\d\d:\d\d)(?:\.\d+)?\](.*)", line))
]
crash = [
    t for _, t in ev if re.search(r"Guru|abort\(|Backtrace|panic|rst:0x|Rebooting", t)
]
print(f"boots={sum('BOOTMARK' in t for _, t in ev)} crash_lines={len(crash)}")
for (t0, name, closing), (t1, end, _) in itertools.pairwise(phases):
    if closing:  # DONE or FAILED to the next appended run's first PHASE is not a phase
        continue
    if end.startswith("FAILED"):
        name += " (FAILED, run stopped)"
    says, dets = [], []  # (device ms, word)
    c = Counter()
    for _, x in (e for e in ev if t0 <= e[0] < t1):
        if m := re.search(r"SAY (\w+) t=(\d+)", x):
            says.append((int(m.group(2)), m.group(1)))
        if m := re.search(r"DETECTED '(.*)' t=(\d+)", x):
            dets.append((int(m.group(2)), m.group(1)))
        if "REENABLE" in x:
            m = re.search(r" (EARLY|INCONCLUSIVE|full) ", x)
            c[m.group(1).lower() if m else "none"] += 1
        if "UNLOADED" in x and "loaded=1" in x:
            c["unload_timeout"] += 1
        elif "UNLOADED" in x:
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
        f" detections={len(dets)} unexplained={unexplained} lat_ms={lat_s} unloads={c['unl']}"
        f" unload_timeout={c['unload_timeout']} pending_after_unload={c['pend']} partial_stride_kept={c['partial']}"
        f" reenable full={c['full']} early={c['early']} inconclusive={c['inconclusive']} none={c['none']}"
    )
# heap within the driver's run only, so boot-time interval lines do not count as the baseline
t_first, t_last = (phases[0][0], phases[-1][0]) if phases else ("", "99")
if heap := [
    x.split("HEAP")[1] for t, x in ev if "HEAP" in x and t_first <= t <= t_last
]:
    print("heap first:", heap[0])
    print("heap last: ", heap[-1])
