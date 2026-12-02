"""cmp_builds.py LABEL_A LABEL_B: byte-compare bare state events with the same (entity, counter) between two builds.

Reads every runs/LABEL-*-s*.jsonl; prints per entity the number of (id, value) pairs present in both builds, how many
differ, and the largest JSON length seen."""

import json
import pathlib
import sys


def load(lab):
    out = {}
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
            if isinstance(v, bool) or v is None:
                continue
            try:
                n = int(v.split(":")[0]) if isinstance(v, str) else int(v)
            except ValueError:
                continue
            out.setdefault((o["id"], n), set()).add(e["data"])
    return out


la, lb = sys.argv[1], sys.argv[2]
# runs/A-*-s*.jsonl would also match the runs of a label B that starts with "A-"
if la.startswith(f"{lb}-") or lb.startswith(f"{la}-"):
    sys.exit(
        f"label {la} or {lb} starts with the other plus '-', so their runs mix; rename one"
    )
a, b = load(la), load(lb)
bad = 0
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
sys.exit("bytes differ between the builds" if bad else 0)
