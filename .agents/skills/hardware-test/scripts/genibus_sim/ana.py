"""ana.py START END [MST SIM]: counts in [START, END] (HH:MM:SS, END second included) from the master and simulator captures.

MST and SIM (both or neither) default to mst.txt and sim.txt (serial_capture.py output).
"""

from pathlib import Path
import re
import sys

s, e = sys.argv[1], sys.argv[2]
mst, sim = sys.argv[3:5] if len(sys.argv) > 4 else ("mst.txt", "sim.txt")


def lines(path: str) -> list[str]:
    out = []
    with Path(path).open(encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"\[(\d\d:\d\d:\d\d)", line)
            if m and s <= m.group(1) <= e:
                out.append(line)
    return out


M = lines(mst)
S = lines(sim)
if not M:
    sys.exit(
        f"no master lines in [{s}, {e}]: wrong window or a capture without timestamps"
    )


def c(L: list[str], p: str) -> int:
    return sum(1 for line in L if re.search(p, line))


print(
    "master TX", c(M, r"genibus:\d+\]: TX"),
    "RX", c(M, r"genibus:\d+\]: RX"),
    "errors", c(M, r"Request to 0x"),
    "connected", c(M, r"genibus_ble:\d+\].*Connected"),
    "disconnected", c(M, r"genibus_ble.*Disconnected"),
    "speed publishes", c(M, r"'Pump speed' >> [0-9]"),
    "nan publishes", c(M, r"'Pump .*' >> nan"),
    "W/E", c(M, r"\]\[[WE]\]\[(genibus|grundfos)"),
)  # fmt: skip
print(
    "sim REQ", c(S, r"REQ #"),
    "REPLY", c(S, r"REPLY #"),
    "long 36B/2 writes", c(S, r"36 bytes in 2 writes"),
    "faults", c(S, r"FAULT"),
    "conns", c(S, r"CONN #"),
)  # fmt: skip
for line in M:
    if "HEAP" in line:
        print(line.strip())
