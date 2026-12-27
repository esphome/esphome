"""ana.py NAME...: per build, cycles per line for filtered (f), matched (m), mean/min/max over all runs of all boots."""

import pathlib
import re
import statistics
import sys

N = 10000
for name in sys.argv[1:]:
    f, m, hf, hm, mhz, boots = [], [], set(), set(), None, 0
    for fn in sorted(pathlib.Path().glob(f"{name}-b*-bench.txt")):
        txt = fn.read_text(encoding="utf-8")
        if not (cpu := re.search(r"CPU (\d+) MHz", txt)):
            print(f"{fn}: no Report, skipped")
            continue
        boots += 1
        mhz = cpu.group(1)
        res = "".join(
            line.split("RES ", 1)[1]
            for line in txt.splitlines()
            if "RES " in line and "RESEND" not in line
        )
        for r in re.finditer(r"r(\d+) f=(\d+)/(\d+) m=(\d+)/(\d+) e=(\d+)", res):
            f.append(int(r[2]) / N)
            m.append(int(r[4]) / N)
            hf.add(int(r[3]))
            hm.add(int(r[5]))

    if not f or not m:
        print(f"{name:7} boots={boots} no complete runs")
        continue

    def s(v, mhz=mhz):
        return f"{statistics.mean(v):7.1f} cyc ({min(v):.1f}-{max(v):.1f}) {statistics.mean(v) / int(mhz):6.2f} us"

    print(
        f"{name:7} boots={boots} runs={len(f)} {mhz}MHz  filtered {s(f)} | matched {s(m)} | hits f{sorted(hf)} m{sorted(hm)}"
    )
