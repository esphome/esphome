"""win.py SERIAL: per OISET window (soak lines skipped), the URL tail and the longest `took a long time` until the
next OISET."""

import pathlib
import re
import sys

cur, mx, out = None, 0, []
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if "OISET" in line:
            if cur:
                out.append((cur, mx))
            cur = None if "rnd/" in line else line.split("OISET ")[1].strip()[-40:]
            mx = 0
        elif cur and (
            m := re.search(r"took a long time for an operation \((\d+) ms", line)
        ):
            mx = max(mx, int(m.group(1)))
if cur:
    out.append((cur, mx))
for u, m in out:
    print(f"{m:6d}  {u}")
