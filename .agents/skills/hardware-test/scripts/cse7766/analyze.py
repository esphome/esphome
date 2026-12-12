"""analyze.py OBS_FILE [SKIP_S]: per-entity summary of an observe.py capture (full entity names), the device-side
frame counter, the warn flag from the counters.yaml line, and every cse7766 warning or error line. SKIP_S drops the first
seconds (after a reboot). Exits 1 when the capture has no counter line, no parsed frame or no sensor reading."""

import contextlib
import math
import pathlib
import re
import statistics
import sys

txt = (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
)
skip = float(sys.argv[2]) if len(sys.argv) > 2 else 0
vals, fr, warnflags, warn = {}, [], [], []
for line in txt:
    m = re.match(r"^\[\s*([0-9.]+)\] (.*)$", line)
    if not m:
        continue
    t, rest = float(m.group(1)), m.group(2)
    if t < skip:
        continue
    if rest.startswith("LOG "):
        if c := re.search(
            r"frames parsed: (\d+) in 10 s \(total \d+\) warn=(\d)", rest
        ):
            fr.append(int(c.group(1)))
            warnflags.append((round(t), int(c.group(2))))
        if "cse7766" in rest and ("[W]" in rest or "[E]" in rest or "Invalid" in rest):
            warn.append(f"{t:.1f} {rest[4:]}")
        continue
    n, _, v = rest.rpartition(": ")
    with contextlib.suppress(ValueError):
        vals.setdefault(n, []).append(float(v))
for n in sorted(vals):
    # NaN (power factor below the chip's minimum current) is counted, not averaged
    nan = sum(math.isnan(x) for x in vals[n])
    if not (v := [x for x in vals[n] if math.isfinite(x)]):
        print(f"  {n:24s} n={len(vals[n]):3d} no finite value")
        continue
    print(
        f"  {n:24s} n={len(v):3d} mean={statistics.fmean(v):9.4f} min={min(v):9.4f} max={max(v):9.4f} first={v[0]:.4f} last={v[-1]:.4f}"
        + (f" nan={nan}" if nan else "")
    )
print(
    f"  frames/10s: n={len(fr)} min={min(fr) if fr else None} max={max(fr) if fr else None} mean={statistics.fmean(fr) if fr else 0:.2f}"
)
print(
    f"  warn flag samples: {warnflags[:4]}{' ...' if len(warnflags) > 4 else ''} set_count={sum(w for _, w in warnflags)}/{len(warnflags)}"
)
print(f"  warning/error lines: {len(warn)}")
for w in warn[:8]:
    print("   ", w)
if not fr or not vals:
    sys.exit(
        "no counter line or no sensor reading in the capture (counters.yaml missing, or the API link dropped?)"
    )
if not any(fr):
    sys.exit("the counter lines show no parsed frame")
