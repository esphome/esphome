"""Per case button press (uacase marker lines from cases.yaml): what the speaker did in the next 3.5 s.

usage: presssum.py DEVLOG (an apilogcap.py capture of an instrument.py build)

START held and applied (ms, loops, finish in batch), START dropped by a later stop, FINISH seen (state), finish
completed, settle replays, and whether transfers were still being taken 2 to 3 s later (playback resumed).
Exits non-zero when a press stalled, has no verdict (flowing=?), a Held finish helper task was not created, or the
capture has an apilogcap reconnect marker or a DBG counter that went down (a gap or reboot: presses may be missing).
Every failure names the gaps and resets found.
"""

from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).parent))
from devlog import gap_note, lines  # noqa: E402

L = list(lines(sys.argv[1]))
gaps, note = gap_note([text for _, text in L])
rows: dict[str, list[tuple[list[str], bool | None, list[str]]]] = {}
no_helper = 0
for i, (t0, text) in enumerate(L):
    no_helper += "held finish: helper task not created" in text
    m = re.search(r"\[uacase:\d+\]: (.*)", text)
    if not m or m[1].startswith("held finish: helper"):
        continue
    notes: list[str] = []
    taken: list[tuple[float, int, str]] = []
    for t, k in L[i + 1 :]:
        dt = (t - t0).total_seconds()
        if dt > 3.5:
            break
        if "deferred START applied" in k:
            notes.append("held+applied " + re.search(r"after .*", k)[0])
        elif "held START dropped" in k:
            notes.append("held START dropped")
        elif "FINISH command seen" in k:
            notes.append("FINISH in state " + k.split("state ")[-1])
        elif "finish completed" in k:
            notes.append(f"finish completed at +{dt * 1000:.0f} ms")
        elif "settle replayed" in k:
            notes.append("settle replay")
        elif "DBG state=" in k:
            taken.append(
                (
                    dt,
                    int(re.search(r"taken=(\d+)", k)[1]),
                    re.search(r"state=(\d)", k)[1],
                )
            )
    # None: fewer than two DBG samples 1.5 s or more after the press (capture gap), so no verdict
    late = [n for dt, n, _ in taken if dt >= 1.5]
    flowing = late[-1] > late[-2] if len(late) >= 2 else None
    rows.setdefault(m[1], []).append((notes, flowing, [s for _, _, s in taken]))
if not rows:
    sys.exit(f"no uacase press markers in the capture; {note}")
stalled = unknown = 0
for kind, rs in rows.items():
    print(
        f"== {kind}: {len(rs)} presses, playback flowing again 2-3 s later in {sum(f is True for _, f, _ in rs)}"
    )
    for n, (notes, flowing, st) in enumerate(rs, 1):
        stalled += flowing is False
        unknown += flowing is None
        print(
            f"  {n:2d} states={','.join(st)} flowing={'?' if flowing is None else 'yes' if flowing else 'NO'} | {'; '.join(notes)}"
        )
fails = [
    f"{n} {what}"
    for n, what in (
        (stalled, "presses with playback not flowing 2-3 s later"),
        (unknown, "presses with no verdict (too few DBG samples)"),
        (no_helper, "Held finish presses whose helper task was not created"),
        (gaps, "capture gaps or counter resets"),
    )
    if n
]
if fails:
    sys.exit(f"{'; '.join(fails)}; {note}")
