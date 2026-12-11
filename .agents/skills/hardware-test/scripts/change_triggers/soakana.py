"""soakana.py NAME...: soak deltas of trigger counters vs raw expectations and the driver model."""

import json
import pathlib
import re
import sys

LBL = [
    "fan_on",
    "fan_off",
    "fan_dir",
    "fan_osc",
    "speedA",
    "speedB",
    "preset",
    "mono_on1",
    "mono_on2",
    "mono_off1",
    "mono_off2",
    "mono_state",
    "bin_on",
    "bin_off",
    "bin_state",
    "blind_opened",
    "blind_closed",
    "blind_opening",
    "blind_closing",
    "blind_idle",
]


def parse(r):
    a, b = r.split("|")
    pairs = [tuple(map(int, p.split("/"))) for p in a.split()]
    heap = int(re.search(r"heap=(\d+)", b).group(1))
    up = int(re.search(r"uptime=(\d+)", b).group(1))
    return pairs, heap, up


if len(sys.argv) < 2:
    sys.exit(__doc__)
total_bad = 0
for n in sys.argv[1:]:
    d = json.loads(pathlib.Path(f"{n}-soak.json").read_text(encoding="utf-8"))
    p0, h0, u0 = parse(d["r0"])
    p1, h1, u1 = parse(d["r1"])
    m = d["model"]
    model = {
        "fan_on": m["fan"][1],
        "fan_off": m["fan"][2],
        "mono_on1": m["mono"][1],
        "mono_on2": m["mono"][1],
        "mono_off1": m["mono"][2],
        "mono_off2": m["mono"][2],
        "bin_on": m["bin"][1],
        "bin_off": m["bin"][2],
        "blind_opened": m["blind"][1],
        "blind_closed": m["blind"][2],
    }
    bad = 0
    out = []
    tot = 0
    for i, lbl in enumerate(LBL):
        dc = p1[i][0] - p0[i][0]
        de = p1[i][1] - p0[i][1]
        tot += dc
        mm = model.get(lbl)
        ok = dc == de and (mm is None or mm == dc)
        bad += not ok
        out.append(f"{lbl}={dc}" + ("" if ok else f"(exp {de} model {mm})"))
    bad += u1 <= u0  # a reboot resets the counters, so equal deltas prove nothing
    heaps = [int(x) for x in re.findall(r"heap=(\d+)", " ".join(d["reports"]))]
    print(
        f"{n}: steps={d['steps']} fired={tot} bad={bad} uptime {u0}->{u1}s heap {h0}->{h1} min={min(heaps)} max={max(heaps)}"
    )
    print("  " + " ".join(out))
    total_bad += bad
sys.exit(1 if total_bad else 0)  # a mismatching soak fails the run
