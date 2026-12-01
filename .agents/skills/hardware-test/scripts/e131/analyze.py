"""analyze.py TAG: per scenario window, the SUM loop counts by pixel class and the CHG lines (from TAG-log.txt and
TAG-send.txt). Windows: [event start + 0.6 s, event end] on host time."""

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


send = [line.rstrip() for line in read_lines(f"{tag}-send.txt")]
log = [line.rstrip() for line in read_lines(f"{tag}-log.txt")]
sums, chgs = [], []
for line in log:
    m = re.match(
        r"\[(\d\d:\d\d:\d\d\.\d+)\].*SUM t=\d+ loops=(\d+) chg=(\d+) supp=(\d+) R=(\d+) G=(\d+) B=(\d+) Z=(\d+) MIX=(\d+) OTH=(\d+)",
        line,
    )
    if m:
        sums.append((ts(m[1]), [int(x) for x in m.groups()[1:]]))
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*CHG t=\d+ sig=(\S+)", line)
    if m:
        chgs.append((ts(m[1]), m[2]))
ev = {}
scen = None
for line in send:
    m = re.match(r"\[(\d\d:\d\d:\d\d)\] (S\d|ENDALL)", line)
    if m:
        scen = m[2]
        continue
    m = re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\] (\S+) (START|LAST|TERMINATED)", line)
    if m and scen:
        ev[(scen, m[2], m[3])] = ts(m[1])


def win(name, a, b):
    s = [v for t, v in sums if a + 1.05 <= t <= b]
    tot = [sum(x) for x in zip(*s, strict=True)] if s else [0] * 9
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
        if t0 < t < t1 and pred(g):
            return t - t0
    return None


def E(s, n, k):  # noqa: N802
    return ev.get((s, n, k))


if E("S1", "B", "START"):
    print("S1 priority 100 vs 150")
    win("A only", E("S1", "A", "START"), E("S1", "B", "START"))
    win("B active (no term)", E("S1", "B", "START"), E("S1", "B", "LAST"))
    win("after B stops (to +2.4 s)", E("S1", "B", "LAST"), E("S1", "B", "LAST") + 2.4)
    print(
        f"   return to R after B LAST: {first_after(E('S1', 'B', 'LAST'), lambda g: g == 'R' * 10)} s"
    )
    win("B2 active (then term)", E("S1", "B2", "START"), E("S1", "B2", "LAST"))
    print(
        f"   return to R after B2 LAST (termination start): "
        f"{first_after(E('S1', 'B2', 'LAST'), lambda g: g == 'R' * 10, E('S1', 'A', 'LAST'))} s"
    )
    win(
        "after B2 term (to end)",
        E("S1", "B2", "TERMINATED") + 0.3,
        E("S1", "A", "LAST"),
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
    win("after B4 term", E("S4", "B4", "TERMINATED") + 0.3, E("S4", "A", "LAST"))
if E("S5", "Mover", "START"):
    print("S5 malformed")
    win("A + count too large", E("S5", "Mover", "START"), E("S5", "Mover", "LAST"))
    win("A + count 0", E("S5", "M0", "START"), E("S5", "M0", "LAST"))
