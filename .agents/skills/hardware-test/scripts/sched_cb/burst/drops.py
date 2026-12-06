"""drops.py [--step STEP] RES...: heap drop per worst-case step (free just before the command minus the low-water).

Without --step: the median drop per step. With --step: every round's drop, pool size and pending count for one step.
The drop cancels out the heap history of the boot, which the absolute low-water mark does not.
"""

import argparse
from pathlib import Path
import re
import statistics

RESULT = re.compile(
    r"RESULT (.*?) free=(\d+) blk=\d+ wmin=(\d+) wminblk=\d+.* pool=(\d+) .*wpend=(\d+)"
)


def rounds(path: str) -> dict[str, list[tuple[int, int, int]]]:
    pre = None
    out: dict[str, list[tuple[int, int, int]]] = {}
    with Path(path).open(encoding="utf-8", errors="replace") as f:
        for line in f:
            if not (m := RESULT.search(line)):
                continue
            if m[1] == "pre":
                pre = int(m[2])
                continue
            if " round=" in m[1] and pre is not None:
                out.setdefault(m[1].split(" round=")[0], []).append(
                    (pre - int(m[3]), int(m[4]), int(m[5]))
                )
            pre = None
    return out


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--step")
    ap.add_argument("res", nargs="+")
    a = ap.parse_args()
    for path in a.res:
        r = rounds(path)
        if a.step:
            v = r.get(a.step, [])
            print(
                f"{path}: drops={[x[0] for x in v]} pool={[x[1] for x in v]} "
                f"wpend={[x[2] for x in v]}"
            )
        else:
            meds = "  ".join(
                f"{k}: {int(statistics.median(x[0] for x in v))}" for k, v in r.items()
            )
            print("==", path, meds)


if __name__ == "__main__":
    main()
