"""lp_an.py RUN.txt: one row per LP case with the driver warnings seen during it."""

import collections
import pathlib
import re
import sys

case = None
warn = collections.defaultdict(collections.Counter)
rows = []
for line in (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    m = re.search(r"LP CASE (\S+)", line)
    if m:
        case = m.group(1)
        continue
    if ("[sx127x" in line or ("[lp" in line and "BADPKT" not in line)) and (
        "[W]" in line or "[E]" in line
    ):
        msg = re.sub(r"\d+", "#", line.split("]: ", 1)[-1].strip())[:70]
        warn[case][msg] += 1
    m = re.search(r"LP RESULT (.*)", line)
    if m:
        kv = dict(x.split("=", 1) for x in m.group(1).split() if "=" in x)
        rows.append((kv["case"], kv))
for name, kv in rows:
    w = "; ".join(f"{k} x{v}" for k, v in warn[name].items())
    print(
        f"{name:20} n={kv['n']:>3} ok={kv['ok']:>3} bad={kv['bad']} miss={kv['missing']} extra={kv['extra']} stray={kv['stray']} "
        f"rssi={kv['rssi']} snr={kv['snr']} ov={kv['model_overruns']} fifo_max={kv['fifo_max']} uf={kv['underflow']} | {w}"
    )
