"""analyze3.py TAG: per CASE run, the device CHG signatures, take-over and leave lines and web calls, timed from the
run's first source START (host clock). Exit 0 only means every capture is complete; judge the sequences by hand."""

import re
import sys

from e131common import hms, read_lines, reboots, sum_gap

tag = sys.argv[1]


ev = []
supp = []
for line in read_lines(f"{tag}-log.txt"):
    if m := re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*SUM t=\d+ loops=\d+ chg=\d+ supp=(\d+)", line
    ):
        supp.append((hms(m[1]), int(m[2])))
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*CHG t=\d+ sig=(\S+)", line)
    if m:
        ev.append((hms(m[1]), m[2]))
        continue
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*Source '(\S+)' \(priority (\d+)\) takes over", line
    )
    if m:
        ev.append((hms(m[1]), f"<{m[2]}>"))
        continue
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*Source (lost|terminated)", line)
    if m:
        ev.append((hms(m[1]), f"<{m[2]}>"))
runs, cur = [], None
for line in read_lines(f"{tag}-send.txt"):
    m = re.match(r"\[(\d\d:\d\d:\d\d)\] CASE (\S+) (\S+)", line)
    if m:
        if cur:
            cur["end"] = hms(m[1])
            runs.append(cur)
        cur = {"case": m[2], "rep": m[3], "start": hms(m[1]), "t0": None, "host": []}
        continue
    w = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\] WEB (FAIL \d+ )?effect=([\w.]+)", line)
    if w and cur:
        cur["host"].append((hms(w[1]), f"[web {w[2] or ''}{w[3]}]"))
        cur["webfail"] = cur.get("webfail", 0) + bool(w[2])
        continue
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\] (\S+) (START|LAST|TERMINATED)( \S+)?", line
    )
    if m and cur:
        if m[3] == "START" and cur["t0"] is None:
            cur["t0"] = hms(m[1])
        if m[3] in ("LAST", "TERMINATED"):
            cur["host"].append((hms(m[1]), f"[{m[2]} {m[3]}]"))
bad = 0
if cur and cur["case"] != "end":
    print("send log truncated, last run has no end marker")
    bad = 1
    cur["end"] = float("inf")
    runs.append(cur)
if not any(r["case"] != "end" for r in runs):
    sys.exit("no CASE runs in the send log")
for r in runs:
    if r["case"] == "end":
        continue
    t0 = r["t0"] or r["start"]
    seq = sorted([(a, b) for a, b in ev if r["start"] <= a < r["end"]] + r["host"])
    ns = sum(n for t, n in supp if r["start"] <= t < r["end"])
    inc = f" INCOMPLETE: {ns} CHG lines suppressed" if ns else ""
    if (g := sum_gap([t for t, _ in supp], t0, r["end"])) > 3.5:
        inc += f" INCOMPLETE: no device SUM for {g:.1f} s"
    if not any(not b.startswith("<") for a, b in ev if r["start"] <= a < r["end"]):
        inc += " INVALID: no device CHG (every case changes the colour)"
    if r.get("webfail"):
        inc += " INVALID: web_server call failed"
    bad += bool(inc)
    print(
        f"{r['case']} {r['rep']}: "
        + " ".join(f"{b}@{a - t0:.2f}" for a, b in seq)
        + inc
    )
for t in reboots(read_lines(f"{tag}-log.txt")):
    print(f"device rebooted at {t}")
    bad += 1
sys.exit(bad)
