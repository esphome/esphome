"""analyze2.py TAG: per CASE run, the CHG sequence (relative to the run start) and the case checks."""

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


def ts(s):
    return hms(s)


def tsc(s):
    return hms(s)


chg = []
term = []
gaps = []
for line in read_lines(f"{tag}-log.txt"):
    mt = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*terminated its stream", line)
    mg = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*GAP t=\d+ g=(\d+)", line)
    if mg:
        gaps.append(
            (
                hms(mg[1]),
                int(mg[2]),
            )
        )
    if mt:
        term.append(hms(mt[1]))
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*CHG t=(\d+) sig=(\S+)(?: age=(\d+))?", line
    )
    if m:
        chg.append(
            (
                hms(m[1]),
                int(m[4]) if m[4] else -1,
                m[3],
            )
        )
runs, cur = [], None
for line in read_lines(f"{tag}-send.txt"):
    m = re.match(r"\[(\d\d:\d\d:\d\d)\] CASE (\S+) (\S+)", line)
    if m:
        if cur:
            cur["end"] = tsc(m[1])
            runs.append(cur)
        cur = {"case": m[2], "rep": m[3], "start": tsc(m[1]), "ev": {}}
        continue
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\] (\S+) (START|LAST|TERMINATED|PRIO \d+)", line
    )
    if m and cur:
        cur["ev"].setdefault(
            f"{m[2]} {m[3]}",
            hms(m[1]),
        )
name = {"R" * 10: "A", "G" * 10: "B", "B" * 10: "C", "Y" * 10: "D"}
for r in runs:
    if r["case"] == "end":
        continue
    ev = r["ev"]
    t0 = ev.get("A START", r["start"])
    seq = [(t, dt, name.get(s, s)) for t, dt, s in chg if r["start"] <= t < r["end"]]
    if not seq:
        print(r["case"], r["rep"], "no CHG")
        continue
    s = " ".join(f"{n}@{t - t0:+.2f}" for t, _, n in seq)
    extra = ""
    if r["case"] == "c1" and "A LAST" in ev:
        g = [(t, dt) for t, dt, n in seq if n == "B" and t > ev["A LAST"]]
        # device clock: A's last packet ~ device time of first A CHG + (A LAST - A START)
        if g:
            extra = (
                f"gap host={g[0][0] - ev['A LAST']:.3f}s device frame age={g[0][1]} ms"
            )
    if r["case"] in ("c2", "c3", "c4"):
        bad = {"c2": "C", "c3": "C", "c4": "A"}[r["case"]]
        # from the terminating source's LAST packet, just before its termination burst
        kt = ev.get("A LAST") if r["case"] != "c4" else ev.get("C LAST")
        after = [n for t, _, n in seq if kt and t > kt]
        mx = max([g for t, g in gaps if kt and kt - 3 <= t <= kt + 1.5] or [0])
        extra = f"after term: {after}  forbidden {bad} shown: {after.count(bad)}  max stream gap near term={mx} ms"
    if r["case"] == "c1b":
        extra = (
            f"changes={len(seq)} B shown {sum(1 for *_, n in seq if n == 'B')} times"
        )
    nt = sum(1 for t in term if r["start"] <= t < r["end"])
    print(f"{r['case']} {r['rep']:>5}: {s}  | {extra} | device terminated lines={nt}")
