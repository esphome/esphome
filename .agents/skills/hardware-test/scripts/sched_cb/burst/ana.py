"""ana.py RES... : per build, group the driver's RESULT lines by step and print the low-water marks.

For each burst type: runs, resets, median and lowest window low-water (wmin), lowest largest block (wminblk),
highest pool size and highest pending count. Chain and worst-case steps likewise.
"""

from pathlib import Path
import re
import statistics
import sys


def parse(path: str) -> list[tuple[str, dict[str, str], dict[str, str]]]:
    rows = []
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.search(r"RESULT (.*?) free=", line)
        if not m:
            continue
        label = m[1]
        kv = dict(re.findall(r"(\w+)=([\d,/\-]+)", line[line.find("free=") :]))
        lab = dict(re.findall(r"(\w+)=([\w\-.]+)", label))
        rows.append((label, lab, kv))
    return rows


def key(label: str, lab: dict[str, str]) -> str | None:
    if label.startswith("burst"):
        return f"burst {lab['n']}x{lab['size']}"
    if label.startswith("chain par"):
        return "chain"
    if " round=" in label:
        return label.split(" round=", maxsplit=1)[0]
    return None


for path in sys.argv[1:]:
    rows = parse(path)
    groups = {}
    for label, lab, kv in rows:
        k = key(label, lab)
        if k is None:
            continue
        g = groups.setdefault(
            k,
            {
                "wmin": [],
                "blk": [],
                "pool": [],
                "pend": [],
                "resets": 0,
                "got": [],
                "n": 0,
            },
        )
        g["n"] += 1
        g["resets"] += int(lab.get("resets", 0))
        if int(lab.get("resets", 0)) == 0:
            g["wmin"].append(int(kv["wmin"]))
            g["blk"].append(int(kv["wminblk"]))
            g["got"].append(int(lab.get("got", -1)))
        g["pool"].append(int(kv["pool"]))
        g["pend"].append(int(kv["wpend"]))
    print("==", path)
    print(
        f"{'step':22} runs resets  wmin_med  wmin_low  blk_low  pool_max pend_max got_ok"
    )
    for k, g in groups.items():
        med = int(statistics.median(g["wmin"])) if g["wmin"] else -1
        low = min(g["wmin"]) if g["wmin"] else -1
        bl = min(g["blk"]) if g["blk"] else -1
        n_ok = sum(
            1
            for x in g["got"]
            if k.startswith("burst") and x == int(k.split()[1].split("x")[0])
        )
        print(
            f"{k:22} {g['n']:4} {g['resets']:6} {med:9} {low:9} {bl:8} {max(g['pool']):9} {max(g['pend']):8} "
            f"{n_ok}/{len(g['got'])}"
        )
    for label, _lab, kv in rows:
        if label in ("baseline", "final", "chain end"):
            print(
                f"  {label}: free={kv['free']} blk={kv['blk']} pool={kv['pool']} min={kv['min']} minblk={kv['minblk']}"
            )
