"""timing.py [SIM]: per fault in the simulator capture (default sim.txt), device-time gaps to the next request.

Uses the device millis (`t=`) on REQ #, REPLY # and FAULT lines, not capture timestamps.
"""

from pathlib import Path
import re
import sys

ev = []
with Path(sys.argv[1] if len(sys.argv) > 1 else "sim.txt").open(
    encoding="utf-8", errors="replace"
) as f:
    for line in f:
        m = re.search(r"\[sim:\d+\](?:\[BTC_TASK\])?: (.*)", line)
        if m:
            ev.append(m.group(1))


def t(text: str) -> int:
    return int(re.search(r"t=(\d+)", text).group(1))


for i, e in enumerate(ev):
    if not e.startswith("FAULT") or "t=" not in e:
        continue
    # the faulted REQ is the nearest REQ at or before the FAULT line
    req = next((x for x in reversed(ev[: i + 1]) if x.startswith("REQ #")), None)
    if req is None:
        continue
    tr = t(req)
    after = ev[i + 1 :]
    nxt = next((x for x in after if x.startswith("REQ #") and t(x) > tr), None)
    # a disconnect or suppression ends the faulty reply; a later REPLY belongs to another request
    rep = None
    for x in after:
        if x.startswith(("DISC", "REPLY suppressed")):
            break
        if x.startswith("REPLY #"):
            rep = x
            break
    kind = e.split(" t=")[0]
    line = f"{kind:34s} req t={tr}"
    # no reply and drop mid-reply leave no REPLY line of their own
    has_reply = rep and not any(k in kind for k in ("no reply", "drop"))
    if has_reply:
        line += f"  reply done +{t(rep) - tr} ms"
    if nxt:
        line += f"  next REQ +{t(nxt) - tr} ms"
    if has_reply and nxt:
        line += f" (= {t(nxt) - t(rep)} ms after the faulty reply)"
    print(line)
