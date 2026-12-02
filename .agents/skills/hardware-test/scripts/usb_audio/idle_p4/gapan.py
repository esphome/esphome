"""gapan.py CAP PHASE: track-to-track gaps on the USB speaker inside PHASE, from a track's last played frame (its
IDLE/STOPPED line) to the first transfer of the next track (the first state line whose played count grew)."""

import pathlib
import re
import statistics
import sys

ph = sys.argv[2]
inph, gaps, end = False, [], None
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := re.search(r"PHASE (\S+) t=", line):
            inph, end = m[1] == ph, None
            continue
        if not inph:
            continue
        m = re.search(
            r"ST usb (\S+)->(\S+) t=([\d.]+) played=(\d+) last_play=([\d.]+)", line
        )
        if not m:
            continue
        if m[2] in ("IDLE", "STOPPED") and int(m[4]) > 0:
            end = (int(m[4]), float(m[5]))
        elif end and int(m[4]) > end[0]:
            gaps.append(float(m[5]) - end[1])
            end = None
if gaps:
    print(
        f"{sys.argv[1]} {ph}: n={len(gaps)} median={statistics.median(gaps):.0f} ms "
        f"min={min(gaps):.0f} max={max(gaps):.0f}"
    )
else:
    print("none")
