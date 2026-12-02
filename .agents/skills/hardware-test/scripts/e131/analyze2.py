"""analyze2.py TAG: per CASE run, the CHG sequence (relative to the run start) and the case checks."""

import re
import sys

from e131common import hms, read_lines, reboots, sum_gap

tag = sys.argv[1]


chg = []
term = []
gaps = []
supp = []
for line in read_lines(f"{tag}-log.txt"):
    if m := re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*SUM t=\d+ loops=\d+ chg=\d+ supp=(\d+)", line
    ):
        supp.append((hms(m[1]), int(m[2])))
    mt = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*terminated its stream", line)
    mg = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*GAP t=\d+ g=(\d+)", line)
    if mg:
        gaps.append((hms(mg[1]), int(mg[2])))
    if mt:
        term.append(hms(mt[1]))
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*CHG t=(\d+) sig=(\S+)(?: age=(\d+))?", line
    )
    if m:
        chg.append((hms(m[1]), int(m[4]) if m[4] else -1, m[3]))
runs, cur = [], None
for line in read_lines(f"{tag}-send.txt"):
    m = re.match(r"\[(\d\d:\d\d:\d\d)\] CASE (\S+) (\S+)", line)
    if m:
        if cur:
            cur["end"] = hms(m[1])
            runs.append(cur)
        cur = {"case": m[2], "rep": m[3], "start": hms(m[1]), "ev": {}}
        continue
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\] (\S+) (START|LAST|TERMINATED|PRIO \d+)", line
    )
    if m and cur:
        cur["ev"].setdefault(
            f"{m[2]} {m[3]}",
            hms(m[1]),
        )
if cur and cur["case"] != "end":
    print("send log truncated, last run has no end marker")
    cur["end"] = float("inf")
    runs.append(cur)
invalid = int(bool(cur) and cur["case"] != "end")
if not any(r["case"] != "end" for r in runs):
    sys.exit("no CASE runs in the send log")
name = {"R" * 10: "A", "G" * 10: "B", "B" * 10: "C", "Y" * 10: "D"}
for r in runs:
    if r["case"] == "end":
        continue
    ev = r["ev"]
    t0 = ev.get("A START", r["start"])
    seq = [(t, dt, name.get(s, s)) for t, dt, s in chg if r["start"] <= t < r["end"]]
    if (g := sum_gap([t for t, _ in supp], t0, r["end"])) > 3.5:
        print(
            r["case"],
            r["rep"],
            f"no device SUM for {g:.1f} s, capture lost, run invalid",
        )
        invalid += 1
        continue
    if not seq:
        print(r["case"], r["rep"], "no CHG")
        invalid += r["case"] != "c1b"  # c1b may stay steady
        continue
    s = " ".join(f"{n}@{t - t0:+.2f}" for t, _, n in seq)
    extra = ""
    if r["case"] == "c1":
        g = [(t, dt) for t, dt, n in seq if n == "B" and t > ev.get("A LAST", 1e9)]
        # device clock: A's last packet ~ device time of first A CHG + (A LAST - A START)
        if g:
            extra = (
                f"gap host={g[0][0] - ev['A LAST']:.3f}s device frame age={g[0][1]} ms"
            )
        else:
            invalid += 1
            extra = (
                "B never shown after A LAST"
                if "A LAST" in ev
                else "missing A LAST, run invalid"
            )
    if r["case"] in ("c2", "c3", "c4"):
        bad = {"c2": "C", "c3": "C", "c4": "A"}[r["case"]]
        # from the terminating source's LAST packet, just before its termination burst
        kt = ev.get("A LAST") if r["case"] != "c4" else ev.get("C LAST")
        if kt is None:
            print(r["case"], r["rep"], "missing LAST event, run invalid")
            invalid += 1
            continue
        after = [n for t, _, n in seq if t > kt]
        mx = max([g for t, g in gaps if kt - 3 <= t <= kt + 1.5] or [0])
        extra = f"after term: {after}  forbidden {bad} shown: {after.count(bad)}  max stream gap near term={mx} ms"
        invalid += bad in after
        if r["case"] != "c4" and "B" not in after:
            invalid += 1
            extra += "  B never shown after the terminate"
    if r["case"] == "c5":
        # equal priority: the lower CID Blow (B) displaces A, the higher CID Chigh (D) stays out
        win = [
            n
            for t, _, n in seq
            if ev.get("Blow START", 1e9) <= t <= ev.get("Blow LAST", 0)
        ]
        extra = f"during Blow: {win}"
        if "B" not in win or any(n == "D" for *_, n in seq):
            invalid += 1
            extra += "  Blow never shown or Chigh shown"
    if r["case"] == "c1b":
        extra = (
            f"changes={len(seq)} B shown {sum(1 for *_, n in seq if n == 'B')} times"
        )
    nt = sum(1 for t in term if r["start"] <= t < r["end"])
    ns = sum(n for t, n in supp if r["start"] <= t < r["end"])
    note = (
        " INVALID"
        if nt < {"c2": 1, "c3": 2, "c4": 1, "c5": 1}.get(r["case"], 0)
        else ""
    ) + (f" INCOMPLETE supp={ns}" if ns else "")
    invalid += bool(note)
    print(
        f"{r['case']} {r['rep']:>5}: {s}  | {extra} | device terminated lines={nt}{note}"
    )
for t in reboots(read_lines(f"{tag}-log.txt")):
    print(f"device rebooted at {t}")
    invalid += 1
if invalid:
    sys.exit(f"{invalid} run(s) invalid, incomplete or without a handoff: check them")
