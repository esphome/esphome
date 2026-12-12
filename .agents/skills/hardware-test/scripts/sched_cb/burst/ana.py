"""ana.py [--drops [--step STEP]] RES...: per build, summarise the driver's RESULT lines by step.

Default: for each step, runs, resets, median and lowest window low-water (wmin), lowest largest block (wminblk),
highest pool size, highest pending count and complete bursts. --drops: the median heap drop per worst-case step (free
just before the command minus the low-water), which cancels out the heap history of the boot; --step lists every
round's drop, pool size and pending count for one step.
"""

import argparse
from pathlib import Path
import re
import statistics

Row = tuple[str, dict[str, str], dict[str, str]]


def parse(path: str) -> list[Row]:
    rows = []
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if not (m := re.search(r"RESULT (.*?) (free=.*)", line)):
            continue
        lab = dict(re.findall(r"(\w+)=([\w\-.]+)", m[1]))
        rows.append((m[1], lab, dict(re.findall(r"(\w+)=([\d,/\-]+)", m[2]))))
    return rows


def key(label: str, lab: dict[str, str]) -> str | None:
    if label.startswith("burst"):
        return f"burst {lab['n']}x{lab['size']}"
    if label.startswith("chain resets"):
        return "chain"
    if " round=" in label:
        return label.split(" round=", maxsplit=1)[0]
    return None


def tables(path: str, rows: list[Row]) -> None:
    groups: dict[str, dict] = {}
    for label, lab, kv in rows:
        if (k := key(label, lab)) is None:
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
        resets = int(lab.get("resets", 0))
        g["resets"] += resets
        if resets == 0 and lab.get("phase_resets", "0") == "0":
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
        low = min(g["wmin"], default=-1)
        bl = min(g["blk"], default=-1)
        sent = int(k.split()[1].split("x")[0]) if k.startswith("burst") else None
        n_ok = sum(x == sent for x in g["got"])
        print(
            f"{k:22} {g['n']:4} {g['resets']:6} {med:9} {low:9} {bl:8} {max(g['pool']):9} {max(g['pend']):8} "
            f"{n_ok}/{len(g['got'])}"
        )
    for label, _lab, kv in rows:
        if label in ("baseline", "final", "chain end"):
            print(
                f"  {label}: free={kv['free']} blk={kv['blk']} pool={kv['pool']} min={kv['min']} minblk={kv['minblk']}"
            )


def drops(path: str, rows: list[Row], step: str | None) -> None:
    pre = None
    out: dict[str, list[tuple[int, int, int]]] = {}
    for label, lab, kv in rows:
        if label == "pre":
            pre = int(kv["free"])
            continue
        if " round=" in label and pre is not None and lab.get("resets", "0") == "0":
            out.setdefault(label.split(" round=")[0], []).append(
                (pre - int(kv["wmin"]), int(kv["pool"]), int(kv["wpend"]))
            )
        pre = None
    if step:
        v = out.get(step, [])
        print(
            f"{path}: drops={[x[0] for x in v]} pool={[x[1] for x in v]} wpend={[x[2] for x in v]}"
        )
    else:
        print(
            "==",
            path,
            "  ".join(
                f"{k}: {int(statistics.median(x[0] for x in v))}"
                for k, v in out.items()
            ),
        )


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--drops", action="store_true")
    ap.add_argument("--step")
    ap.add_argument("res", nargs="+")
    a = ap.parse_args()
    for path in a.res:
        rows = parse(path)
        if a.drops:
            drops(path, rows, a.step)
        else:
            tables(path, rows)


if __name__ == "__main__":
    main()
