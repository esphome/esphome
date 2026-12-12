"""check_nd.py SERIAL_CAPTURE [DRIVE_LOG]: compare every 'STATE id = v' line with the box model's recent
'BOX ANS node N' answers (ducond.hpp), count requests per minute and per node, mode writes per node, resets,
'No answer' and unknown mode lines.
Entity ids follow gen_nd.py: mode/flow_level/time_remaining = node 1, *_nX = node X; freq_* = request level.
With DRIVE_LOG (drive_nd.py output), every SET must show up, in order, as a box mode write to that node and code
(nodes 1 to 5; node 9 is absent and gets none). Fails on a crash marker or a second BOX BOOT."""

import collections
import pathlib
import re
import sys

MODES = {
    "AUTO": 0x00,
    "MAN1": 0x04,
    "MAN2": 0x05,
    "MAN3": 0x06,
    "EMPT": 0x07,
    "CNT1": 0x08,
    "CNT2": 0x09,
    "CNT3": 0x0A,
    "MAN1x2": 0x84,
    "MAN2x2": 0x85,
    "MAN3x2": 0x86,
    "MAN1x3": 0xC4,
    "MAN2x3": 0xC5,
    "MAN3x3": 0xC6,
}
ANS = re.compile(r"BOX ANS node (\d+) mode (\w\w) flow (\d+) req (\d+) time (\d+)")
ST = re.compile(r"STATE (\w+) = (\S+)")
REQ = re.compile(r"^\[(\d\d):(\d\d):\d\d\].*BOX REQ fn (\w\w) (\S+)")
recent = collections.defaultdict(lambda: collections.deque(maxlen=6))
bad, checked = [], collections.Counter()
per_min, per_node, writes = collections.Counter(), collections.Counter(), []
counts = collections.Counter()
shapes = collections.Counter()
SENT = re.compile(r"\]: Sent (\S+)")
MODEWR = re.compile(r"BOX MODEWR node (\d+) code (\w\w)")
for line in (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    if m := ANS.search(line):
        recent[int(m[1])].append(
            {
                "mode": int(m[2], 16),
                "flow": int(m[3]),
                "req": int(m[4]),
                "time": int(m[5]),
            }
        )
    elif m := ST.search(line):
        eid, val = m[1], m[2]
        node = int(eid.rsplit("_n", 1)[1]) if "_n" in eid else 1
        field = (
            "mode"
            if eid.startswith("mode")
            else "req"
            if eid.startswith("freq")
            else "time"
            if eid.startswith("time")
            else "flow"
        )
        want = MODES.get(val, -1) if field == "mode" else round(float(val))
        checked[eid] += 1
        if not any(a[field] == want for a in recent[node]):
            bad.append(
                f"{eid}={val} not in last answers {list(recent[node])[-3:]}: {line.strip()}"
            )
    if m := REQ.search(line):
        per_min[f"{m[1]}:{m[2]}"] += 1
        b = bytes.fromhex(m[4].replace(".", ""))
        if m[3] == "0C" and len(b) >= 2:
            per_node[(b[0], b[1])] += 1
    if m := SENT.search(line):
        f = m[1].split(":")
        shapes[":".join(f[:2] + ["id"] + f[3:-2])] += 1
    if m := MODEWR.search(line):
        writes.append((int(m[1]), int(m[2], 16)))
    for k in (
        "BOX BOOT",
        "No answer",
        "Unknown mode",
        "rst:",
        "Guru",
        "Exception",
        "WDT",
    ):
        if k in line and (
            k in ("BOX BOOT", "No answer", "Unknown mode") or "rst:" not in line
        ):
            counts[k] += 1
print("checked", dict(checked))
print("mismatch", len(bad))
for b in bad[:10]:
    print("  ", b)
mins = sorted(per_min.items())
print("requests per minute", [v for _, v in mins])
print(
    "status reads per node (sub 02)",
    {n: c for (s, n), c in sorted(per_node.items()) if s == 2},
)
print("mode writes", writes)
print("counts", dict(counts))
print("request shapes (len:fn:id:data)", dict(sorted(shapes.items())))
fail = bool(bad) or not checked
if counts["BOX BOOT"] > 1 or counts["Guru"] or counts["Exception"] or counts["WDT"]:
    print("FAIL: crash marker or reboot in the capture")
    fail = True
if len(sys.argv) > 2:
    want = []
    for d in pathlib.Path(sys.argv[2]).read_text(encoding="utf-8").splitlines():
        if len(f := d.split()) == 4 and f[1] == "SET":
            node = int(f[2].rsplit("_n", 1)[1]) if "_n" in f[2] else 1
            if node <= 5:
                want.append((node, MODES[f[3]]))
    it = iter(writes)
    if not all(w in it for w in want):
        print(
            "FAIL: mode writes", writes, "do not contain the planned", want, "in order"
        )
        fail = True
sys.exit(1 if fail else 0)
