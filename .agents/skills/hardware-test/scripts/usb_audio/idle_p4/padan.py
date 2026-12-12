"""padan.py CAP: per phase, the silence padding writes (PADW) before the drain/finish call, between that call and the
second write (mid-stream, with bytes) and after it. Writes the driver refused (rc != 0) are not counted."""

from collections import defaultdict
import pathlib
import re
import sys

res = defaultdict(list)


def flush(name: str | None, ev: list[tuple]) -> None:
    if name is None:
        return
    calls = [e[1] for e in ev if e[0] == "end"]
    b2 = [e[1] for e in ev if e[0] == "b2"]
    pre = mid = mid_bytes = post = 0
    for kind, t, *n in ev:
        if kind != "pad":
            continue
        if not calls or t < calls[0]:
            pre += 1
        elif b2 and t < b2[0]:
            mid += 1
            mid_bytes += n[0]
        else:
            post += 1
    res[name].append((pre, mid, mid_bytes, post))


cur, ev = None, []
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := re.search(r"PHASE (\S+) t=", line):
            flush(cur, ev)
            cur, ev = m[1], []
        elif m := re.search(r"BEEP end \S+.* t=([\d.]+)", line):
            ev.append(("end", float(m[1])))
        elif m := re.search(r"BEEP2 begin t=([\d.]+)", line):
            ev.append(("b2", float(m[1])))
        elif m := re.search(r"PADW (\d+) B rc=0 .* t=([\d.]+)", line):
            ev.append(("pad", float(m[2]), int(m[1])))
flush(cur, ev)
for k, v in res.items():
    print(f"{k:16s} (pre,mid,mid_bytes,post) {v}")
