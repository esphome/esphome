"""an.py CAP: one row per device start command (CMD start/start_cont/start_cut) with device-clock timings.
idle/end/err = on_idle/on_end/on_error count in the segment, mic = 'Starting Microphone' count,
idle->on_end = the first running=0 edge to the first on_end, stop->idle = CMD stop to running=0,
mp = media player states (raw numbers), stop_before = "Response stopped before playback" lines,
order = R request, r RUN_START, e RUN_END, E on_end, I on_idle, S stop, X error, D disconnect.
block = the longest "took a long time" loop block in ms.
A plain `CMD start` within 6 s of a stop is that row's restart, not a row of its own."""

from pathlib import Path
import re
import sys

rows = []
cur = None
for line in (
    Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    m = re.search(r"\bt=(\d+)", line)
    t = int(m.group(1)) if m and "vat" in line else None
    if (
        "CMD start " in line
        and cur is not None
        and cur["stop"] is not None
        and t - cur["stop"] < 6000
        and cur.get("restart") is None
    ):
        cur["restart"] = t
        continue
    if "CMD start" in line:
        cur = {
            "cmd": line.split("CMD ")[1].split()[0],
            "t0": t,
            "idle": 0,
            "end": 0,
            "err": 0,
            "mic": 0,
            "edge0": None,
            "stop": None,
            "end_t": None,
            "stop_before": 0,
            "mp": [],
            "nocli": 0,
            "wfail": 0,
            "ann_fin": 0,
            "req": 0,
            "order": "",
        }
        rows.append(cur)
        continue
    if cur is None:
        continue
    for k, c in (
        ("EV on_idle", "I"),
        ("EV on_end", "E"),
        ("EV on_error", "X"),
        ("Requesting start", "R"),
        ("CMD stop", "S"),
        ("Assist Pipeline ended", "e"),
        ("EV client_disconnected", "D"),
        ("Assist Pipeline running", "r"),
    ):
        if k in line:
            cur["order"] += c
    if "EV on_idle" in line:
        cur["idle"] += 1
    if "EV on_end" in line:
        cur["end"] += 1
        if cur["end_t"] is None:
            cur["end_t"] = t
    if "EV on_error" in line:
        cur["err"] += 1
    if "Starting Microphone" in line:
        cur["mic"] += 1
    if "Requesting start" in line:
        cur["req"] += 1
    if "No API client connected" in line:
        cur["nocli"] += 1
    if "Packet write failed" in line:
        cur["wfail"] += 1
    if "Announcement finished playing" in line:
        cur["ann_fin"] += 1
    if "Response stopped before playback" in line:
        cur["stop_before"] += 1
    if "MP state=" in line:
        cur["mp"].append(line.split("MP state=")[1].split()[0])
    if "CMD stop" in line and cur["stop"] is None:
        cur["stop"] = t
    if "EDGE running=0" in line and cur["edge0"] is None:
        cur["edge0"] = t
    if (
        "EDGE running=1" in line
        and cur.get("restart") is not None
        and cur.get("restart_run") is None
    ):
        cur["restart_run"] = t
    if m := re.search(r"took a long time for an operation \((\d+) ms", line):
        cur["block"] = max(cur.get("block", 0), int(m[1]))
    if (
        "EDGE running=0" in line
        and cur["stop"] is not None
        and cur.get("stop_edge") is None
    ):
        cur["stop_edge"] = t
if not rows:
    sys.exit("no start commands in the capture")
for i, r in enumerate(rows):
    s2i = (
        (r["stop_edge"] - r["stop"])
        if r["stop"] is not None and r.get("stop_edge")
        else None
    )
    i2e = (r["end_t"] - r["edge0"]) if r["end_t"] and r["edge0"] else None
    dur = (r["edge0"] - r["t0"]) if r["edge0"] and r["t0"] else None
    print(
        f"{i:2d} {r['cmd']:10s} order={r['order']} start->idle={dur} idle={r['idle']} end={r['end']} err={r['err']} mic={r['mic']} req={r['req']} "
        f"wfail={r['wfail']} nocli={r['nocli']} idle->on_end={i2e} stop->idle={s2i} stop_before={r['stop_before']} "
        f"ann_fin={r['ann_fin']} mp={','.join(r['mp'])} block={r.get('block')} "
        f"restart_after_stop={None if r.get('restart') is None else (r['restart'] - r['stop'])} "
        f"restart_ran_at={None if r.get('restart_run') is None else (r['restart_run'] - r['stop'])}"
    )
