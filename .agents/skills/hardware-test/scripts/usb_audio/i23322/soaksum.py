"""Summarize a run on an instrument.py build (DBG lines once a second).

usage: soaksum.py DEVLOG (an apilogcap.py capture)

Prints the largest ring_bytes and ring_max against buffer_size, warning counts, the seconds where the speaker was
RUNNING with bytes counted in the ring but took no transfer (a stall is a run of them), transfers per second and the
overcount (count above the driver's real fill) statistics.
Exits non-zero on any stalled second (the recipe gives no threshold), any failed write (wr_fail) or ring_bytes above
the buffer, and on a capture gap or a reboot (an apilogcap reconnect marker, or a cumulative counter that went down,
which would hide earlier failures). Timeout retries (wr_timeout, back-pressure while a volume request holds the
driver) are printed only.
"""

from itertools import pairwise
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).parent))
from devlog import lines, session_gaps  # noqa: E402

dev = [text for _, text in lines(sys.argv[1])]
spk = [
    {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", t)}
    for t in dev
    if "DBG state=" in t
]
if not spk:
    sys.exit("no DBG state lines: is this an instrument.py build?")
print(
    f"samples={len(spk)} buffer={spk[0]['buffer']} max ring_bytes={max(d['ring_bytes'] for d in spk)} "
    f"max ring_max={max(d['ring_max'] for d in spk)}"
)
for pat in (
    "over its buffer",
    "ring space",
    "Failed to set speaker",
    "transfer errors",
    "[E]",
):
    print(f"{pat!r}: {sum(pat in t for t in dev)}")
running = [(a, b) for a, b in pairwise(spk) if a["state"] == b["state"] == 2]
stalled = run = worst = 0
for a, b in pairwise(spk):
    # Idle after a stream end (the mixer leaves its output running, ring empty) is not a stall.
    if (
        a["state"] == b["state"] == 2
        and b["taken"] == a["taken"]
        and b["ring_bytes"] > 0
    ):
        stalled += 1
        run += 1
        worst = max(worst, run)
    else:
        run = 0
print(
    f"running seconds with audio queued but no transfer taken: {stalled}, longest run {worst}"
)
if deltas := sorted(
    b["taken"] - a["taken"] for a, b in running if b["taken"] > a["taken"]
):
    print(
        f"transfers per second while running: min {deltas[0]} median {deltas[len(deltas) // 2]} max {deltas[-1]}"
    )
last = spk[-1]
if "wr_timeout" not in last:
    sys.exit(
        "no wr_timeout in the DBG line: rebuild with the current instrument.py (wr_fail counted timeouts)"
    )
print(
    f"wr_ok={last['wr_ok']} wr_fail={last['wr_fail']} wr_timeout={last['wr_timeout']} (retried, not a failure) "
    f"parks={last['parks']} over_events={last['over_events']} "
    f"over_episodes={last['over_episodes']} over_max_total={last['over_max_total']} B "
    f"over_longest={last['over_longest_us'] / 1000:.1f} ms"
)
if om := sorted(d["over_max"] for d in spk if d["state"] == 2):
    print(
        f"per-second max overcount while running: median {om[len(om) // 2]} B, p99 {om[int(len(om) * 0.99)]} B, "
        f"max {om[-1]} B"
    )
over = sum(d["ring_bytes"] > d["buffer"] for d in spk)
print(
    f"max over_open at a dump: {max(d['over_open_us'] for d in spk) / 1000:.1f} ms; "
    f"seconds with ring_bytes > buffer: {over}"
)
# counters are cumulative since boot: one going down means a reboot reset them
resets = sum(
    any(b[k] < a[k] for k in ("taken", "wr_ok", "wr_fail", "parks"))
    for a, b in pairwise(spk)
)
gaps = session_gaps(sys.argv[1])
print(f"counter resets: {resets}, apilogcap reconnect markers: {gaps}")
if stalled or last["wr_fail"] or over or resets or gaps:
    sys.exit(
        f"FAIL: stalled seconds {stalled}, wr_fail {last['wr_fail']}, seconds over the buffer {over}, "
        f"counter resets {resets}, capture gaps {gaps}"
    )
