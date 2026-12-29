"""analyze.py CAP: per-request summary of a smt100sim capture (cases, then soak counts)."""

import pathlib
import re
import sys

REQ = re.compile(
    r"SIM REQ (\d+) mode (\S+) t=(\d+) dt=(\d+) \| prev cycle loop on (\d+)/(\d+) samples, enables (\d+)"
)
PUB = re.compile(r"PUB req (\d+) \+(\d+) ms c=(\S+) p=(\S+) m=(\S+) t=(\S+) v=(\S+)")
WARN = re.compile(r"SIM WARN (on|off) at \+(\d+) ms")
TX = re.compile(r"SIM TX for req (\d+) at \+(\d+) ms: '(.*)'")
NCASES = 22  # must match the length of CASES in smt100sim.hpp
SMTW = re.compile(r"\[W\]\[smt100[^\]]*\]: (.*)")

reqs: dict[int, dict] = {}
cur = 0
restarts = 0
for line in (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    if "HWT PRE-SETUP" in line and cur:  # a reboot, even with no request after it
        restarts += 1
        reqs.clear()
        cur = 0
    elif m := REQ.search(line):
        n = int(m[1])
        if n <= cur:  # counter restarted: the device rebooted, keep only the last boot
            restarts += 1
            reqs.clear()
        if cur in reqs:
            reqs[cur]["loop"] = (int(m[5]), int(m[6]), int(m[7]))
        cur = n
        reqs[n] = {"mode": m[2], "dt": int(m[4]), "ev": [], "pubs": [], "warn": []}
    elif cur not in reqs:
        continue
    elif m := PUB.search(line):
        reqs[cur]["pubs"].append((int(m[2]), m[3], m[4], m[5], m[6], m[7]))
        reqs[cur]["ev"].append(
            f"+{m[2]} PUB c={m[3]} p={m[4]} m={m[5]} t={m[6]} v={m[7]}"
        )
    elif m := WARN.search(line):
        reqs[cur]["warn"].append(m[1])
        reqs[cur]["ev"].append(f"+{m[2]} WARN {m[1]}")
    elif m := TX.search(line):
        reqs[cur]["ev"].append(f"+{m[2]} rx'{m[3]}'(req {m[1]})")
    elif m := SMTW.search(line):
        reqs[cur]["ev"].append(f"W: {m[1].strip()}")

last = max(reqs) if reqs else 0
for n in sorted(reqs):
    r = reqs[n]
    if n > NCASES:
        break
    lp = r.get("loop", ("?", "?", "?"))
    print(
        f"#{n:2} {r['mode']:10} loop {lp[0]}/{lp[1]} en {lp[2]} | "
        + " ; ".join(r["ev"])
    )

# the last request may still be waiting for its answer; check it only once it published
soak = [n for n in reqs if n > NCASES and (n < last or reqs[n]["pubs"])]
bad = [n for n in soak if [p[1] for p in reqs[n]["pubs"]] != [str(10000 + n)]]
good = len(soak) - len(bad)
warns = sum(len(reqs[n]["warn"]) for n in soak)
dts = [reqs[n]["dt"] for n in soak]
lat = [reqs[n]["pubs"][0][0] for n in soak if reqs[n]["pubs"]]
en = [reqs[n]["loop"][2] for n in soak if "loop" in reqs[n]]
on = [
    reqs[n]["loop"][0] / max(1, reqs[n]["loop"][1]) for n in soak if "loop" in reqs[n]
]
if soak:
    print(
        f"SOAK requests {soak[0]}..{soak[-1]} ({len(soak)}): exact one publish of own answer {good}, "
        f"warn events {warns}, bad {bad[:10]}, dt {min(dts)}..{max(dts)} ms, publish latency "
        f"{min(lat) if lat else '-'}..{max(lat) if lat else '-'} ms, loop enables per cycle {set(en)}, "
        f"loop on share {f'{min(on):.3f}..{max(on):.3f}' if on else '-'}"
    )
fails = []
if restarts:
    fails.append(
        f"request counter restarted {restarts} time(s), only the last boot is summarized"
    )
if not soak:
    fails.append(
        f"no complete soak request: capture ends at request {last} (cases end at {NCASES})"
    )
if bad:
    fails.append(f"{len(bad)} soak request(s) did not publish exactly their own answer")
for f in fails:
    print(f"FAIL: {f}")
sys.exit(1 if fails else 0)
