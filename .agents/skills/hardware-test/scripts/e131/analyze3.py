"""analyze3.py TAG: per CASE run, the device CHG signatures, take-over and leave lines and web calls, timed from the
run's first source START (host clock)."""

import pathlib
import re
import sys


def hms(s):
    """Seconds since midnight of an HH:MM:SS[.fff] stamp."""
    h, m, sec = s.split(":")
    return int(h) * 3600 + int(m) * 60 + float(sec)


def read_lines(path):
    return pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()


tag = sys.argv[1]


def t(s):
    return hms(s)


def tc(s):
    return hms(s)


ev = []
for line in read_lines(f"{tag}-log.txt"):
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*CHG t=\d+ sig=(\S+)", line)
    if m:
        ev.append((t(m[1]), m[2]))
        continue
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*Source '(\S+)' \(priority (\d+)\) takes over", line
    )
    if m:
        ev.append((t(m[1]), f"<{m[2]}>"))
        continue
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*Source (lost|terminated)", line)
    if m:
        ev.append((t(m[1]), f"<{m[2]}>"))
runs, cur = [], None
for line in read_lines(f"{tag}-send.txt"):
    m = re.match(r"\[(\d\d:\d\d:\d\d)\] CASE (\S+) (\S+)", line)
    if m:
        if cur:
            cur["end"] = tc(m[1])
            runs.append(cur)
        cur = {"case": m[2], "rep": m[3], "start": tc(m[1]), "t0": None, "host": []}
        continue
    w = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\] WEB effect=(\w+)", line)
    if w and cur:
        cur["host"].append((t(w[1]), f"[web {w[2]}]"))
        continue
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\] (\S+) (START|LAST|TERMINATED)( \S+)?", line
    )
    if m and cur:
        if m[3] == "START" and cur["t0"] is None:
            cur["t0"] = t(m[1])
        if m[3] in ("LAST", "WEB") or (m[3] == "TERMINATED"):
            cur["host"].append((t(m[1]), f"[{m[2]} {m[3]}]"))
for r in runs:
    if r["case"] == "end":
        continue
    t0 = r["t0"] or r["start"]
    seq = sorted([(a, b) for a, b in ev if r["start"] <= a < r["end"]] + r["host"])
    print(f"{r['case']} {r['rep']}: " + " ".join(f"{b}@{a - t0:.2f}" for a, b in seq))
