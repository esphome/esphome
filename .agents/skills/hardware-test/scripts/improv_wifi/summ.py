"""summ.py NAME: per step counts from out/NAME.raw and out/NAME.drv.txt: connect attempts (and how many went to
another network than the one sent), Auth Leave, expected-leave lines, failures, saves, adapter restarts, scans.
SSIDs are not printed."""

import pathlib
import re
import sys

n = sys.argv[1]
out = pathlib.Path(__file__).resolve().parent / "out"
raw = re.sub(
    r"\x1b\[[0-9;]*m", "", (out / f"{n}.raw").read_bytes().decode("utf-8", "replace")
)
res = {}
for line in (out / f"{n}.drv.txt").read_text().splitlines():
    if m := re.match(r"RESULT (\S+) (.*)", line):
        res[m[1]] = m[2]
COUNTS = {
    "authleave": r"reason=.Auth Leave",
    "exp_attempt": r"Expected leave of the previous attempt",
    "exp_ap": r"Expected leave of the previous AP",
    "failed": r"Connecting to network failed",
    "saving": r"preferences:[0-9]+.: Saving",
    "restart": r"Restarting adapter",
    "scans": r"Starting scan",
}
steps = re.split(r"\n### HOST +[\d.]+ STEP (\S+) send\n", raw)
print(f"{n}:")
for lbl, body in zip(steps[1::2], steps[2::2], strict=False):
    body = body.split(f"STEP {lbl} end")[0]
    want = re.findall(r"Received settings: SSID=(.*), password=", body)
    conns = re.findall(r"Connecting to '(.*)' \(.*\(priority", body)
    other = sum(1 for c in conns if c not in want)
    counts = " ".join(f"{k}={len(re.findall(p, body))}" for k, p in COUNTS.items())
    print(
        f"  {lbl:22s} {res.get(lbl, ''):40s} attempts={len(conns)} other_net={other} {counts}"
    )
