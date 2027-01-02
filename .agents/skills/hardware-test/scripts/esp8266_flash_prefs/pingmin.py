"""pingmin.py PING_LOG: ping replies and timeouts per minute from run.sh's TAG-ping.txt.

Reads the time stamp ping puts on each line (`--apple-time` on macOS, `-D` on Linux). A minute with replies 0 while the
device log shows it connected is a ping silence, not a crash.
"""

from collections import Counter
import pathlib
import re
import sys
import time

APPLE = re.compile(r"(\d\d:\d\d):\d\d\.\d+ ")
EPOCH = re.compile(r"\[(\d+)\.\d+\] ")

replies: Counter[str] = Counter()
timeouts: Counter[str] = Counter()
# Ping lines are in time order, so the order minutes are first seen in is chronological.
seen: dict[str, None] = {}
day, last = 0, ""
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := APPLE.match(line):
            # No date in the macOS stamp: count midnight wraps so days stay apart.
            day += m[1] < last
            last = m[1]
            minute = f"+{day}d {m[1]}" if day else m[1]
        elif m := EPOCH.match(line):
            minute = time.strftime("%m-%d %H:%M", time.localtime(int(m[1])))
        else:
            continue
        # ttl= is only on echo replies; macOS prints ICMP errors as "36 bytes from ...: Destination Host Unreachable".
        if "ttl=" in line:
            replies[minute] += 1
        elif "timeout" in line or "no answer" in line or "Unreachable" in line:
            timeouts[minute] += 1
        else:
            continue
        seen[minute] = None
if not seen:
    sys.exit(f"no time stamped ping lines in {sys.argv[1]}")
for minute in seen:
    print(f"{minute} replies {replies[minute]:5d} timeouts {timeouts[minute]:5d}")
