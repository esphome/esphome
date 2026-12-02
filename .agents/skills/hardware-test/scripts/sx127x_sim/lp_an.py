"""lp_an.py RUN.txt: one row per LP case with the driver warnings seen during it.

Exits 1 when a case started twice (a reboot), a case has no LP RESULT, LP ALLDONE is missing, a bitrate
mismatch is logged, or a case other than block15/block20 (expected overruns) has bad, missing, extra or stray packets.
"""

import collections
import pathlib
import re
import sys

case = None
cases = []
done = False
warn = collections.defaultdict(collections.Counter)
rows = []
for line in (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    m = re.search(r"LP CASE (\S+)", line)
    if m:
        case = m.group(1)
        cases.append(case)
        continue
    done = done or "LP ALLDONE" in line
    if (
        "[sx127x" in line
        or "[sxair" in line
        or ("[lp" in line and "BADPKT" not in line)
    ) and ("[W]" in line or "[E]" in line):
        msg = re.sub(r"\d+", "#", line.split("]: ", 1)[-1].strip())[:70]
        warn[case][msg] += 1
    m = re.search(r"LP RESULT (.*)", line)
    if m:
        kv = dict(x.split("=", 1) for x in m.group(1).split() if "=" in x)
        rows.append((kv["case"], kv))
if warn[None]:
    print(f"{'(setup)':20} | " + "; ".join(f"{k} x{v}" for k, v in warn[None].items()))
for name, kv in rows:
    w = "; ".join(f"{k} x{v}" for k, v in warn[name].items())
    print(
        f"{name:20} n={kv['n']:>3} ok={kv['ok']:>3} bad={kv['bad']} miss={kv['missing']} extra={kv['extra']} stray={kv['stray']} "
        f"rssi={kv['rssi']} snr={kv['snr']} ov={kv['model_overruns']} lost_sync={kv['lost_sync']} "
        f"fifo_max={kv['fifo_max']} uf={kv['underflow']} | {w}"
    )
fail = []
if dup := sorted(n for n, k in collections.Counter(cases).items() if k > 1):
    fail.append(f"cases started twice (reboot?): {' '.join(dup)}")
if missing := sorted(set(cases) - {n for n, _ in rows}):
    fail.append(f"cases without LP RESULT: {' '.join(missing)}")
if not done:
    fail.append("no LP ALLDONE")
if any("LP BRMISMATCH" in m for w in warn.values() for m in w):
    fail.append("LP BRMISMATCH logged")
if wrong := [
    n
    for n, kv in rows
    if not re.match(r"block(15|20)_", n)
    and any(kv[x] != "0" for x in ("bad", "missing", "extra", "stray"))
]:
    fail.append(f"cases with bad, missing, extra or stray packets: {' '.join(wrong)}")
for f in fail:
    print("FAIL:", f)
sys.exit(1 if fail else 0)
