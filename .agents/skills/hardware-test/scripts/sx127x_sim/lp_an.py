"""lp_an.py RUN.txt: one row per LP case with the driver warnings seen during it.

Exits 1 on a crash or more than one boot, when a case started twice (a reboot), a case has no LP RESULT, LP ALLDONE is missing, a bitrate
mismatch, a failed configure() or a stream timeout is logged, the soak allocated or has no LP SOAK line, or a case has bad, extra, stray or missing
packets, an underflow, or an overrun (block15/block20 may overrun and miss packets).
"""

import collections
import pathlib
import re
import sys

case = None
cases = []
done = None
soak = None
warn = collections.defaultdict(collections.Counter)
rows = []
boots = resets = crashes = 0
for line in (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    boots += "Running through setup()" in line
    resets += "rst:0x" in line
    crashes += bool(re.search(r"Guru Meditation|abort\(\) was called|Backtrace:", line))
    m = re.search(r"LP CASE (\S+)", line)
    if m:
        case = m.group(1)
        cases.append(case)
        continue
    if m := re.search(r"LP ALLDONE cases=(\d+)", line):
        done = int(m.group(1))
    if (
        "[sx127x" in line
        or "[sxair" in line
        or ("[lp" in line and "BADPKT" not in line)
    ) and ("[W]" in line or "[E]" in line):
        msg = re.sub(r"\d+", "#", line.split("]: ", 1)[-1].strip())[:70]
        warn[case][msg] += 1
    if m := re.search(r"LP SOAK .*allocs=(\d+) frees=(\d+)", line):
        soak = m.groups()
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
if boots > 1 or resets > 1 or crashes:  # the capture starts from one reset
    fail.append(
        f"reboot or crash: {boots} boots, {resets} resets, {crashes} crash lines"
    )
if dup := sorted(n for n, k in collections.Counter(cases).items() if k > 1):
    fail.append(f"cases started twice (reboot?): {' '.join(dup)}")
if missing := sorted(set(cases) - {n for n, _ in rows}):
    fail.append(f"cases without LP RESULT: {' '.join(missing)}")
if done is None:
    fail.append("no LP ALLDONE")
elif len(rows) != done:
    fail.append(f"{len(rows)} LP RESULT rows, firmware ran {done} cases")
logged = " ".join(m for w in warn.values() for m in w)
fail.extend(
    f"{t} logged"
    for t in ("LP BRMISMATCH", "LP NOHOOK", "LP CFGBAD", "LP TIMEOUT")
    if t in logged
)
if ("soak" in cases or any(n == "soak" for n, _ in rows)) and soak != ("0", "0"):
    fail.append(f"soak: allocs/frees={soak} (expected 0/0)")
if wrong := [
    n
    for n, kv in rows
    if any(kv[x] != "0" for x in ("bad", "extra", "stray", "underflow"))
    or (kv["model_overruns"] != "0" and not re.match(r"block(15|20)_", n))
    or (
        kv["missing"] != "0"
        and not (re.match(r"block(15|20)_", n) and kv["model_overruns"] != "0")
    )
]:
    fail.append(
        f"cases with bad, missing, extra or stray packets, underflow or overruns: {' '.join(wrong)}"
    )
for f in fail:
    print("FAIL:", f)
sys.exit(1 if fail else 0)
