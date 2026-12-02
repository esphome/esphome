"""rest_cmp.py A.jsonl B.jsonl [NAME_A NAME_B]: per-domain compare of two rest_ab.py runs.

Prints a domain x (GET, detail, POST, errors) identical/differs table and every differing row.
"""

from __future__ import annotations

from collections import defaultdict
import json
import pathlib
import re
import sys


def load(p: str, name: str | None) -> list[dict]:
    rows = []
    for line in pathlib.Path(p).read_text(encoding="utf-8").splitlines(keepends=True):
        if name:
            line = re.sub(rf"(?<![a-z]){re.escape(name)}(?![a-z])", "DEVNAME", line)
        rows.append(json.loads(line))
    return rows


def domain(row: dict) -> str:
    url = row.get("url", "")
    m = re.match(r"/([a-z_]+)", url)
    return m.group(1) if m else row.get("step", "?")


def cat(row: dict) -> str:
    st = row.get("step", "")
    if st.startswith("get detail="):
        return "detail=state"
    if st.startswith("get detail"):
        return "GET detail=all"
    if st == "get":
        return "GET"
    if st in ("err", "after errors >state"):
        return "errors"
    if st == "reset":
        return "reset"
    return "actions"


def main() -> int:
    a, b = sys.argv[1], sys.argv[2]
    na = sys.argv[3] if len(sys.argv) > 3 else None
    nb = sys.argv[4] if len(sys.argv) > 4 else None
    ra, rb = load(a, na), load(b, nb)
    for f, r in ((a, ra), (b, rb)):
        if not r or r[-1].get("step") != "summary":
            print(f"{f} is incomplete: no summary row")
            return 2
    if len(ra) != len(rb):
        print(f"row count differs: {len(ra)} vs {len(rb)}")
        return 2
    stats: dict[tuple[str, str], list[int]] = defaultdict(lambda: [0, 0])
    diffs = []
    for x, y in zip(ra, rb, strict=False):
        if x.get("url") != y.get("url") or x.get("step") != y.get("step"):
            print(
                "misaligned", x.get("step"), x.get("url"), y.get("step"), y.get("url")
            )
            return 2
        key = (domain(x), cat(x))
        stats[key][0] += 1
        if x != y:
            stats[key][1] += 1
            diffs.append((x, y))
    cats = ["GET", "GET detail=all", "detail=state", "actions", "errors", "reset"]
    doms = sorted({k[0] for k in stats})
    print("| domain | " + " | ".join(cats) + " |")
    print("|---" * (len(cats) + 1) + "|")
    for d in doms:
        cells = []
        for c in cats:
            n, bad = stats.get((d, c), [0, 0])
            cells.append(
                "" if n == 0 else (f"{n} same" if bad == 0 else f"**{bad}/{n} differ**")
            )
        print(f"| {d} | " + " | ".join(cells) + " |")
    both = [
        x for x, y in zip(ra, rb, strict=False) if x.get("code") == -1 == y.get("code")
    ]
    if both:  # equal rows, but nothing was compared
        print(f"\n{len(both)} rows got no response in both runs:")
        for x in both:
            print(f"- {x.get('step')} {x.get('method', '')} {x.get('url', '')}")
    print(f"\n{len(diffs)} differing rows")
    for x, y in diffs:
        print(f"- {x.get('step')} {x.get('method', '')} {x.get('url', '')}")
        for k in sorted(set(x) | set(y)):
            if x.get(k) != y.get(k):
                print(f"    {k}: A={x.get(k)!r}\n    {' ' * len(k)}  B={y.get(k)!r}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
