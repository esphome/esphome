"""recount.py OUT.json: recount each case's parsed tags from the whole log (OUT-logs.txt), so a FRAME line the API
delivered after the case's 1.2 s window (lossy Wi-Fi) still counts. A case's tags lie in [min(expect) - 1, max(expect)];
extras drive.py saw outside every case's range are kept, and tags below the stream's 1000 that fit no case and non-finite
values are printed and saved (unassigned, non_finite).
"""

import json
import math
import pathlib
import re
import sys

out = pathlib.Path(sys.argv[1])
d = json.loads(out.read_text(encoding="utf-8"))
log = out.with_name(out.stem + "-logs.txt").read_text(
    encoding="utf-8", errors="replace"
)
vals = [float(m.group(1)) for m in re.finditer(r"FRAME V=(-?[0-9.]+|-?inf|nan)", log)]
tags = [round(v) for v in vals if math.isfinite(v)]
if odd := [str(v) for v in vals if not math.isfinite(v)]:
    print(f"non-finite FRAME values (false parses): {odd}")
ranges = [
    (min(r["expect"]) - 1, max(r["expect"])) for r in d["results"] if r.get("expect")
]
if loose := [
    t for t in tags if t < 1000 and not any(lo <= t <= hi for lo, hi in ranges)
]:
    print(f"UNASSIGNED tags (false parses?): {loose}")
for r in d["results"]:
    if "expect" not in r:
        continue
    lo, hi = min(r["expect"]) - 1, max(r["expect"])
    got = [t for t in tags if lo <= t <= hi]
    late = [t for t in got if t not in r["got"]]
    r.update(
        got=got,
        lost=[t for t in r["expect"] if t not in got],
        extra=[t for t in got if t not in r["expect"]]
        # extras drive.py saw that belong to no case; a late tag of another case is counted there
        + [
            t
            for t in r["extra"]
            if isinstance(t, str) or not any(a <= t <= b for a, b in ranges)
        ],
        late=late,
    )
    print(
        f"{r['case']:52s} got={got} lost={r['lost']} extra={r['extra']}{' late=' + str(late) if late else ''}"
    )
d.update(non_finite=odd, unassigned=loose)
out.write_text(json.dumps(d, indent=1), encoding="utf-8")
if d.get("link_lost"):
    sys.exit(
        "API link lost during the run: lost frames may be a link failure, not the parser"
    )
