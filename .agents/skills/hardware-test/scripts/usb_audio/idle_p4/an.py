"""an.py CAP...: per-phase summary of a capture.

Per phase: USB speaker state path (S stopped, T starting, R running, I idle, X stopping), UAC ops, the other speakers'
paths, frames written by the beep writer vs played by the USB speaker (from the PHASE markers' played counts), the end
state and its time after the last played audio, the time from the last drain/finish/stop call (beep or usbcall) to that
end, the state at the second write, and warning/error lines.
"""

import pathlib
import re
import sys

R_PH = re.compile(r"PHASE (\S+) t=([\d.]+) played=(\d+)")
R_ST = re.compile(r"ST (\S+) (\S+)->(\S+) t=([\d.]+) played=(\d+) last_play=([\d.]+)")
R_UAC = re.compile(r"UAC (\w+) rc=(-?\d+) t=([\d.]+)")
R_BEEP = re.compile(r"(BEEP2?) (begin|written|end) ?(.*?) t=([\d.]+)(?: state=(\w+))?")
R_CALL = re.compile(r"CALL (finish|stop) t=([\d.]+)")
R_HEAP = re.compile(r"HEAP int free (\d+) min (\d+) largest (\d+) psram free (\d+)")
R_WARN = re.compile(r"\]\[[WE]\]\[|took a long time")
LETTER = {"STOPPED": "S", "STARTING": "T", "RUNNING": "R", "IDLE": "I", "STOPPING": "X"}


def parse(path: str) -> tuple[list[dict], list[tuple]]:
    phases, heap, cur = [], [], None
    with pathlib.Path(path).open(encoding="utf-8", errors="replace") as f:
        for line in f:
            if m := R_PH.search(line):
                if cur:
                    cur["played_end"] = int(m[3])
                cur = {
                    "name": m[1],
                    "played0": int(m[3]),
                    "st": [],
                    "uac": [],
                    "beep": [],
                    "warn": [],
                }
                phases.append(cur)
                continue
            if m := R_HEAP.search(line):
                heap.append(tuple(int(x) for x in m.groups()))
            if cur is None:
                continue
            if m := R_ST.search(line):
                cur["st"].append(
                    (m[1], m[2], m[3], float(m[4]), int(m[5]), float(m[6]))
                )
            elif m := R_UAC.search(line):
                cur["uac"].append(m[1])
            elif m := R_BEEP.search(line):
                cur["beep"].append((m[1], m[2], m[3], float(m[4]), m[5]))
            elif m := R_CALL.search(line):
                cur["beep"].append(("CALL", "end", m[1], float(m[2]), None))
            if R_WARN.search(line):
                cur["warn"].append(line.strip()[:160])
    return phases, heap


def summ(p: dict) -> dict:
    usb = [s for s in p["st"] if s[0] == "usb"]
    out = {
        "path": "".join(LETTER.get(s[2], "?") for s in usb),
        "ops": ",".join(p["uac"]),
    }
    others = {}
    for s in p["st"]:
        if s[0] != "usb":
            others[s[0]] = others.get(s[0], "") + LETTER.get(s[2], "?")
    if others:
        out["chain"] = "/".join(f"{k}:{v}" for k, v in others.items())
    if "played_end" in p:
        out["played"] = p["played_end"] - p["played0"]
    written = 0
    for b in p["beep"]:
        if b[1] == "written" and (m := re.search(r"frames=(\d+)", b[2])):
            written = int(m[1])  # cumulative over both writes
    out["written"] = written
    ends = [s for s in usb if s[2] in ("IDLE", "STOPPED")]
    if ends:
        out["end"] = ends[-1][2]
        out["end_after_play_ms"] = round(ends[-1][3] - ends[-1][5], 1)
    calls = [b for b in p["beep"] if b[1] == "end" and b[2] != "none"]
    if ends and calls and calls[-1][3] > ends[-1][3]:
        # the last call never reached IDLE or STOPPED in this phase
        out["call_to_end_ms"] = "no-end"
    elif ends and calls:
        # first end after the last call, so a stream restarted by the writer is not measured
        end = next(e for e in ends if e[3] >= calls[-1][3])
        out["call_to_end_ms"] = round(end[3] - calls[-1][3], 1)
    if b2 := [b for b in p["beep"] if b[0] == "BEEP2" and b[1] == "begin"]:
        out["beep2_state"] = b2[0][4]
    out["warn"] = len(p["warn"])
    return out


for path in sys.argv[1:]:
    phases, heap = parse(path)
    print(f"== {path}")
    for p in phases:
        if p["name"] == "end":
            continue
        print(f"{p['name']:16s} " + " ".join(f"{k}={v}" for k, v in summ(p).items()))
        for w in p["warn"][:3]:
            print("     ", w)
    if heap:
        print(
            f"heap samples={len(heap)} first={heap[0]} last={heap[-1]} min_int_free={min(h[0] for h in heap)}"
        )
