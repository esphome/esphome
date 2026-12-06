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
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := APPLE.match(line):
            minute = m[1]
        elif m := EPOCH.match(line):
            minute = time.strftime("%H:%M", time.localtime(int(m[1])))
        else:
            continue
        if "bytes from" in line:
            replies[minute] += 1
        elif "timeout" in line or "no answer" in line:
            timeouts[minute] += 1
if not replies and not timeouts:
    sys.exit(f"no time stamped ping lines in {sys.argv[1]}")
for minute in sorted(replies.keys() | timeouts.keys()):
    print(f"{minute} replies {replies[minute]:5d} timeouts {timeouts[minute]:5d}")
