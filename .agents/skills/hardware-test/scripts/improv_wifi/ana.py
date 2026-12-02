"""ana.py NAME: per step from out/NAME.raw.ts: whether the first attempt failed at once (ended in under 0.5 s with
no Disconnected reason), the CONNSTATE 0 delay after the first 'Connecting to', and the Improv outcome (timed at the
reply marker).
ana.py NAME --replace: for steps with a replace, the replacing attempt instead (instant failure, Auth Leave,
expected-leave lines, extra attempts until the outcome); there the replaced attempt's Disconnected reason lines may
come between the replacing attempt and its retry and do not count against an instant failure."""

import pathlib
import sys

from logts import read_ts

n = sys.argv[1]
replace_mode = "--replace" in sys.argv[2:]
lines = read_ts(str(pathlib.Path(__file__).resolve().parent / "out" / f"{n}.raw.ts"))
NEXT = ("Retry phase", "Connected", "Connecting to '")


def attempt(s: str) -> bool:
    return "Connecting to '" in s  # not "Connecting to network failed"


def instant_fail(ev: list[tuple[float, str]], i0: int, allow_reason: bool) -> bool:
    """The attempt at ev[i0] moved to the retry phase within 0.5 s, without a Disconnected reason line unless
    allow_reason."""
    t0 = ev[i0][0]
    nxt = next(((t, s) for t, s in ev[i0 + 1 :] if any(k in s for k in NEXT)), None)
    if nxt is None or "Retry phase" not in nxt[1] or nxt[0] - t0 >= 0.5:
        return False
    return allow_reason or not any(
        "Disconnected" in s for t, s in ev[i0:] if t <= nxt[0]
    )


# split into steps; in replace mode a step starts at its replace marker
steps, cur = [], None
for t, s in lines:
    words = s.split()
    if "STEP" in words and len(words) > words.index("STEP") + 2:
        lbl, kind = words[words.index("STEP") + 1], words[words.index("STEP") + 2]
        if kind == ("replace" if replace_mode else "send"):
            cur = [lbl, []]
            steps.append(cur)
            continue
        if kind == "reply" and cur is not None:
            cur[1].append((t, "REPLY " + words[-1]))
            continue
        if kind in ("send", "end") and cur is not None:
            if kind == "end":
                cur[1].append((t, "END " + words[-1]))
            cur = None
            continue
    if cur is not None:
        cur[1].append((t, s))

if replace_mode:
    cnt = {
        "steps": 0,
        "instant": 0,
        "authleave": 0,
        "extra": 0,
        "exp_attempt": 0,
        "exp_ap": 0,
    }
    for _, ev in steps:
        c = [i for i, (_, s) in enumerate(ev) if attempt(s)]
        if not c:
            continue
        cnt["steps"] += 1
        cnt["instant"] += instant_fail(ev, c[0], allow_reason=True)
        cnt["authleave"] += sum("Auth Leave" in s for _, s in ev)
        cnt["exp_attempt"] += sum("previous attempt" in s for _, s in ev)
        cnt["exp_ap"] += sum("previous AP" in s for _, s in ev)
        cnt["extra"] += len(c) - 1
    print(n, cnt)
    sys.exit()

total = instant = 0
for lbl, ev in steps:
    i0 = next((i for i, (_, s) in enumerate(ev) if attempt(s)), None)
    if i0 is None:
        continue
    c0 = ev[i0][0]
    inst = instant_fail(ev, i0, allow_reason=False)
    cs0 = next((t for t, s in ev[i0:] if "CONNSTATE 0" in s), None)
    end = next(((t, s) for t, s in ev if s.startswith("REPLY")), None)
    total += 1
    instant += inst
    print(
        f"  {lbl:22s} first_attempt_instant_fail={int(inst)} "
        f"conn0_after={'-' if cs0 is None else f'{cs0 - c0:.2f}'} "
        f"outcome_after={'-' if end is None else f'{end[0] - c0:.2f}'} {end[1] if end else ''}"
    )
print(f"{n}: instant first-attempt failures {instant} of {total} steps")
