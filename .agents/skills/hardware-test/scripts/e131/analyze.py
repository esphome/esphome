"""analyze.py TAG: per scenario window, the SUM loop counts by pixel class and the CHG lines (from TAG-log.txt and
TAG-send.txt). On host time, SUM lines from event start + 1.05 s (each covers the second before it), CHG lines from
the event start, both to the event end."""

import re
import sys

from e131common import hms, read_lines, reboots, sum_gap

tag = sys.argv[1]


send = [line.rstrip() for line in read_lines(f"{tag}-send.txt")]
log = [line.rstrip() for line in read_lines(f"{tag}-log.txt")]
sums, chgs = [], []
for line in log:
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*SUM t=\d+ loops=(\d+) chg=(\d+) supp=(\d+) R=(\d+) G=(\d+) B=(\d+) Z=(\d+) MIX=(\d+) OTH=(\d+)",
        line,
    )
    if m:
        sums.append((hms(m[1]), [int(x) for x in m.groups()[1:]]))
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*CHG t=\d+ sig=(\S+)", line)
    if m:
        chgs.append((hms(m[1]), m[2]))
ev = {}
miss = []
scen = None
for line in send:
    m = re.match(r"\[(\d\d:\d\d:\d\d)\] (S\d|ENDALL)", line)
    if m:
        scen = m[2]
        continue
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\] (\S+) (START|LAST|TERMINATED)", line)
    if m and scen:
        ev[(scen, m[2], m[3])] = hms(m[1])


def win(name, a, b, da=0.0, db=0.0):
    if a is None or b is None:
        print(f"  {name:34s} missing")
        miss.append(name)
        return
    a, b = a + da, b + db
    s = [v for t, v in sums if a + 1.05 <= t <= b]
    tot = [sum(x) for x in zip(*s, strict=True)] if s else [0] * 9
    # a window shorter than the gap limit still needs one SUM line (one a second)
    if not s or (g := sum_gap([t for t, _ in sums], a + 1.05, b)) > 3.5:
        miss.append(
            f"{name} (no SUM lines)" if not s else f"{name} (no SUM for {g:.1f} s)"
        )
    elif tot[2]:
        miss.append(f"{name} (supp={tot[2]})")
    c = [(t, g) for t, g in chgs if a <= t <= b]
    sigs = {}
    for _, g in c:
        sigs[g] = sigs.get(g, 0) + 1
    print(
        f"  {name:34s} secs={len(s):3d} loops={tot[0]:6d} chg={tot[1]:5d} R={tot[3]:6d} G={tot[4]:6d} B={tot[5]:6d} "
        f"Z={tot[6]:5d} MIX={tot[7]:6d} OTH={tot[8]:5d} sigs={dict(sorted(sigs.items(), key=lambda x: -x[1])[:4])}"
    )


def first_after(t0, pred, t1=float("inf")):
    for t, g in chgs:
        if t0 is not None and t1 is not None and t0 < t < t1 and pred(g):
            return t - t0
    miss.append("return to R")
    return None


def E(s, n, k):  # noqa: N802
    return ev.get((s, n, k))


if E("S1", "B", "START"):
    print("S1 priority 100 vs 150")
    win("A only", E("S1", "A", "START"), E("S1", "B", "START"))
    win("B active (no term)", E("S1", "B", "START"), E("S1", "B", "LAST"))
    win("after B stops (to +2.4 s)", E("S1", "B", "LAST"), E("S1", "B", "LAST"), db=2.4)
    print(
        f"   return to R after B LAST: "
        f"{first_after(E('S1', 'B', 'LAST'), lambda g: g == 'R' * 10, E('S1', 'B2', 'START'))} s"
    )
    win("B2 active (then term)", E("S1", "B2", "START"), E("S1", "B2", "LAST"))
    print(
        f"   return to R after B2 LAST (termination start): "
        f"{first_after(E('S1', 'B2', 'LAST'), lambda g: g == 'R' * 10, E('S1', 'A', 'LAST'))} s"
    )
    win(
        "after B2 term (to end)",
        E("S1", "B2", "TERMINATED"),
        E("S1", "A", "LAST"),
        da=0.3,
    )
if E("S2", "Blow", "START"):
    print("S2 equal priority")
    win(
        "Blow (cid 01) vs A (cid 02)", E("S2", "Blow", "START"), E("S2", "Blow", "LAST")
    )
    win(
        "Chigh (cid 03) vs A (cid 02)",
        E("S2", "Chigh", "START"),
        E("S2", "Chigh", "LAST"),
    )
if E("S3", "P", "START"):
    print("S3 preview + out of sequence")
    win("A with OOS blue only", E("S3", "A", "START"), E("S3", "P", "START"))
    win("A + preview blue prio 200", E("S3", "P", "START"), E("S3", "P", "LAST"))
if E("S4", "B4", "START"):
    print("S4 B sends 4 of 10 pixels")
    win("B4 active", E("S4", "B4", "START"), E("S4", "B4", "LAST"))
    win("after B4 term", E("S4", "B4", "TERMINATED"), E("S4", "A", "LAST"), da=0.3)
if E("S5", "Mover", "START"):
    print("S5 malformed")
    win("A + count too large", E("S5", "Mover", "START"), E("S5", "Mover", "LAST"))
    win("A + count 0", E("S5", "M0", "START"), E("S5", "M0", "LAST"))
guards = (("S1", "B"), ("S2", "Blow"), ("S3", "P"), ("S4", "B4"), ("S5", "Mover"))
miss += [f"device rebooted at {t}" for t in reboots(log)]
if miss := [s for s, n in guards if not E(s, n, "START")] + miss:
    sys.exit(f"missing: {', '.join(miss)}")
