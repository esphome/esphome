"""ana.py NAME...: per-entity publish_state cycles from the NAME-b<N>.txt boot captures runb.sh writes.

Prints mean, median and range per entity in thousands of cycles for 1000 publishes, plus the levels seen at least
three times (an ESP8266 build can sit on one of two per-boot levels). A round whose callback count is not
s1 1000, s2 1000 and b1 999 or 1000 (the first state after boot may not fire) is left out and counted as bad.
"""

import collections
from pathlib import Path
import re
import statistics
import sys

GOOD_HITS = {1000 + 1000 * 1001 + b1 * 1001 * 1001 for b1 in (999, 1000)}

for name in sys.argv[1:]:
    v = collections.defaultdict(list)
    lv = collections.defaultdict(collections.Counter)
    boots = bad = 0
    mhz = None
    for fn in sorted(Path().glob(f"{name}-b*.txt")):
        t = fn.read_text(encoding="utf-8", errors="replace")
        if "RESEND" not in t:
            continue
        boots += 1
        if m := re.search(r"CPU (\d+) MHz", t):
            mhz = m[1]
        for m in re.finditer(
            r"RES r\d+ s0=(\d+) s1=(\d+) s2=(\d+) b0=(\d+) b1=(\d+) hits=(\d+)", t
        ):
            # lcbench.yaml adds 1 per s1 callback, 1001 per s2 and 1001 * 1001 per b1: counts up to 1000 never collide
            if int(m[6]) not in GOOD_HITS:
                bad += 1
                continue
            for k, x in zip(
                ("s0", "s1", "s2", "b0", "b1"), m.groups()[:5], strict=True
            ):
                c = int(x) / 1000
                v[k].append(c)
                lv[k][round(c)] += 1
    print(f"{name} boots={boots} runs={len(v.get('s0', ()))} bad={bad} {mhz}MHz")
    for k, vals in v.items():
        top = ", ".join(f"{a}x{b}" for a, b in sorted(lv[k].items()) if b >= 3)
        print(
            f"  {k}: mean {statistics.mean(vals):.1f} med {statistics.median(vals):.1f} "
            f"({min(vals):.0f}-{max(vals):.0f}) levels[{top}]"
        )
