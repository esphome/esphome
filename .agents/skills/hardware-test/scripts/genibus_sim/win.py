"""win.py START END [MST SIM]: master and simulator event lines in [START, END] merged by time, frames shortened.

MST and SIM (both or neither) default to mst.txt and sim.txt.
"""

from pathlib import Path
import re
import sys

s, e = sys.argv[1], sys.argv[2]
mst, sim = sys.argv[3:5] if len(sys.argv) > 4 else ("mst.txt", "sim.txt")
P = re.compile(
    r"genibus|grundfos|'Pump (flow|speed)' >>|"
    r"esp32_ble_client.*(CONNECT_EVT|auth|Disconnecting|DISCONNECT_EVT|SEARCH_CMPL)|chk"
)
MAC = re.compile(r"\[([0-9A-F]{2}:){5}[0-9A-F]{2}\] ")
FRAME = re.compile(
    r"(TX|RX|bytes in \d+ (writes|notifies):) (([0-9A-F]{2}[: ]){8})[0-9A-F: ]+"
)
out = []
for path, tag in ((mst, "M"), (sim, "S")):
    with Path(path).open(encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\]", line)
            if not m or not (s <= m.group(1)[:8] <= e):
                continue
            if tag == "S" and ("[sim:" not in line or "STATS" in line):
                continue
            if tag == "M" and not P.search(line):
                continue
            text = FRAME.sub(r"\1 \3...", MAC.sub("", line.strip()))
            out.append((m.group(1), tag, text[len(m.group(0)) :]))
for t, tag, text in sorted(out):
    print(t, tag, text[:150])
