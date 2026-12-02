"""txcmp.py RUN_A CASE_A RUN_B CASE_B: compare the TX command groups (command, length, hash, first bytes) of one case
in each of two captures."""

import difflib
import pathlib
import re
import sys


def case_tx(path: str, case: int) -> list[str]:
    out, cur, done = [], None, False
    with pathlib.Path(path).open(encoding="utf-8", errors="replace") as f:
        for line in f:
            if m := re.search(r"CASE (\d+) mode", line):
                cur = int(m.group(1))
                if cur == case:
                    out = []  # a rerun after a crash starts the case again
                continue
            if cur != case:
                continue
            if m := re.search(r"TX \d+ (c=\S+ n=\d+ h=\S+ d=\S*)", line):
                out.append(m.group(1))
            if m := re.search(r"STEP (\d) start", line):
                out.append(f"--- step {m.group(1)}")
            if "CASEDONE" in line:
                done = True
                break
    if not done or not any(e.startswith("c=") for e in out):
        sys.exit(f"{path}: case {case} has no TX groups or never reached CASEDONE")
    return out


a = case_tx(sys.argv[1], int(sys.argv[2]))
b = case_tx(sys.argv[3], int(sys.argv[4]))
print(f"A {len(a)} entries, B {len(b)} entries, identical={a == b}")
for line in list(difflib.unified_diff(a, b, lineterm="", n=1))[:40]:
    print(line)
