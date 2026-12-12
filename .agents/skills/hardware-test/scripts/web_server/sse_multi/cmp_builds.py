"""cmp_builds.py LABEL_A LABEL_B: byte-compare bare state events with the same (entity, counter) between two builds.

Reads every runs/LABEL-*-s*.jsonl; prints per entity the number of (id, value) pairs present in both builds, how many
differ, and the largest JSON length seen."""

import json
import math
import pathlib
import sys


def counter(v):
    """The counter in a state value, or None for a value the fixture never publishes."""
    if isinstance(v, str):
        try:
            return int(v.split(":")[0])
        except ValueError:
            return None
    if isinstance(v, int) and not isinstance(v, bool):
        return v
    if isinstance(v, float) and math.isfinite(v) and v.is_integer():
        return int(v)
    return None


def load(lab):
    out, skipped = {}, {}
    for f in map(str, pathlib.Path(__file__).parent.glob(f"runs/{lab}-*-s*.jsonl")):
        for line in (
            pathlib.Path(f).read_text(encoding="utf-8", errors="replace").splitlines()
        ):
            e = json.loads(line)
            if e["event"] != "state":
                continue
            o = json.loads(e["data"])
            if "domain" in o:
                continue
            v = o.get("value")
            if isinstance(v, bool):
                continue
            if (n := counter(v)) is None:
                skipped[o["id"]] = skipped.get(o["id"], 0) + 1
                continue
            out.setdefault((o["id"], n), set()).add(e["data"])
    return out, skipped


la, lb = sys.argv[1], sys.argv[2]
# runs/A-*-s*.jsonl would also match the runs of a label B that starts with "A-"
if la.startswith(f"{lb}-") or lb.startswith(f"{la}-"):
    sys.exit(
        f"label {la} or {lb} starts with the other plus '-', so their runs mix; rename one"
    )
(a, sa), (b, sb) = load(la), load(lb)
bad = 0
# a state of a counter entity that is not a counter is a corrupted value, not one to skip
for lab, s, m in ((la, sa, a), (lb, sb, b)):
    for i, c in sorted(s.items()):
        if any(k[0] == i for k in m):
            print(f"{lab}: {i} has {c} states that are not a counter value")
            bad += c
if not a or not b:
    sys.exit("a label matched no runs/LABEL-*-s*.jsonl events")
ids = sorted({k[0] for k in a} | {k[0] for k in b})
for i in ids:
    common = [k for k in a if k[0] == i and k in b]
    diff = sum(1 for k in common if a[k] != b[k])
    bad += diff + (not common)
    multi = sum(1 for k in a if k[0] == i and len(a[k]) > 1) + sum(
        1 for k in b if k[0] == i and len(b[k]) > 1
    )
    ln = max((len(next(iter(a[k]))) for k in common), default=0)
    print(
        f"{i:20s} common={len(common):5d} differ={diff} variants_within_build={multi} json_len={ln}"
    )
sys.exit(
    "bytes differ or counter values are corrupted between the builds" if bad else 0
)
