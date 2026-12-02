"""compare.py PR_CAP DEV_CAP EXPECT: per-case A/B of the frsim capture (esphome#23337) plus the CN105 stream."""

import difflib
import pathlib
import re
import sys

LINE = re.compile(r"^\[\d\d:\d\d:\d\d\]\[(\w)\]\[([\w.]+)(?::\d+)?\]: ?(.*)$")
MARK = {
    "bha": re.compile(r"'bha targets' >> (\d+)"),
    "fda": re.compile(r"Sensitivity: (\d+)"),
    "ld51": re.compile(r"'ld51 t1 distance' >> ([\d.]+)"),
    "pms": re.compile(r"'pms pm1 std' >> (\d+)"),
    "tuya": re.compile(r"'tuya dp101' >> (\d+)"),
}
CN_TAGS = ("mitsubishi_cn105", "climate")
CN_ANSWER = re.compile(r"CN ANSWER #(\d+) ")
CN_MODES = 15  # CN_MODE_COUNT in frsim.hpp


def norm(path):
    cases, cn, cur = {}, [], None
    started = False
    for raw in (
        pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        m = LINE.match(raw.rstrip("\n"))
        if not m:
            continue
        lvl, tag, msg = m.groups()
        if lvl == "C":
            continue
        s = f"[{lvl}][{tag}] {msg.rstrip()}"
        if (
            tag.startswith(CN_TAGS)
            or (tag == "frsim" and msg.startswith("CN "))
            or "'cn AC'" in msg
        ):
            cn.append(s)
            continue
        # Tuya heartbeats follow wall time, not the cases
        if tag.startswith("tuya") and ("CMD=0x00" in msg or "Heartbeat" in msg):
            continue
        if tag == "frsim" and (
            "55 AA 03 00 00 01" in msg or msg.startswith("TUYA HUB cmd")
        ):
            continue
        if tag == "frsim" and msg.startswith("CASE "):
            started = True
            cur = msg.split(" ", 2)[2]
            if cur in cases:  # a reboot replays the cases and would hide the first run
                sys.exit(f"{path}: case {cur} ran twice, did the board reboot?")
            cases[cur] = []
            continue
        if not started:
            continue
        if tag == "frsim" and msg.startswith("ALL CASES DONE"):
            cur = None
            continue
        if cur is not None:
            cases[cur].append(s)
    return cases, cn


pr_cases, pr_cn = norm(sys.argv[1])
dv_cases, dv_cn = norm(sys.argv[2])
expect = [
    ln.split("\t")
    for ln in pathlib.Path(sys.argv[3]).read_text(encoding="utf-8").splitlines()
]
same = diff = 0
miss = []
for name, marks in expect:
    a, b = pr_cases.get(name), dv_cases.get(name)
    if a is None or b is None:
        print(f"MISSING case {name}: pr={a is not None} dev={b is not None}")
        diff += 1
        continue
    if a == b:
        same += 1
    else:
        diff += 1
        print(f"DIFF case {name}")
        for ln in difflib.unified_diff(b, a, "dev", "pr", lineterm="", n=1):
            print("   ", ln)
    comp = name.split(" ")[0]
    got = [m.group(1) for ln in a for m in [MARK[comp].search(ln)] if m]
    miss.extend(
        f"{name}: marker {want} not published (got {got})"
        for want in [x for x in marks.split(",") if x]
        if want not in [g.split(".")[0] for g in got]
    )
print(f"cases identical {same}/{len(expect)}, different {diff}")
for m in miss:
    print("NOT PUBLISHED", m)


def answers(cn):
    return {int(m[1]): i for i, s in enumerate(cn) if (m := CN_ANSWER.search(s))}


# The CN105 model runs on wall time from boot: align both streams on the first answer index they share and compare
# exactly one cycle of every mangling mode; a stream that stops before the cycle ends fails.
pa, da = answers(pr_cn), answers(dv_cn)
k0 = max(min(pa, default=0), min(da, default=0))
k1 = k0 + CN_MODES
if not set(range(k0, k1 + 1)) <= pa.keys() & da.keys():
    print(
        f"CN105 stream INCOMPLETE: answers #{k0}..#{k1} missing (pr {len(pa)}, dev {len(da)} answers)"
    )
    pr_win = dv_win = []
    cn_bad = True
else:
    pr_win, dv_win = pr_cn[pa[k0] : pa[k1]], dv_cn[da[k0] : da[k1]]
    first = next(
        (i for i, (a, b) in enumerate(zip(pr_win, dv_win, strict=False)) if a != b),
        None if len(pr_win) == len(dv_win) else min(len(pr_win), len(dv_win)),
    )
    cn_bad = first is not None
    print(
        f"CN105 answers #{k0}..#{k1 - 1}: pr {len(pr_win)} lines, dev {len(dv_win)} lines, "
        + ("identical" if first is None else f"first difference at line {first}")
    )
    if first is not None:
        for ln in pr_win[max(0, first - 3) : first + 5]:
            print("  pr ", ln)
        for ln in dv_win[max(0, first - 3) : first + 5]:
            print("  dev", ln)


def counts(cases, cn):
    allc = [ln for v in cases.values() for ln in v] + cn
    return {
        k: sum(1 for ln in allc if ln.startswith(k))
        for k in ("[E]", "[W]", "[V]", "[D]")
    }


print("level counts pr ", counts(pr_cases, pr_cn))
print("level counts dev", counts(dv_cases, dv_cn))
sys.exit(1 if diff or miss or cn_bad else 0)
