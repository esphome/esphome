"""Read an apilogcap.py capture: (datetime, text) for every stamped line, and its gap and reboot checks."""

from collections.abc import Iterable, Iterator
from datetime import datetime, timedelta
from itertools import pairwise
from pathlib import Path
import re

STAMP = re.compile(r"^\[(\d\d:\d\d:\d\d\.\d{3})\](.*)")


def lines(path: str) -> Iterator[tuple[datetime, str]]:
    day = timedelta()
    prev = None
    for raw in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if m := STAMP.match(raw):
            t = datetime.strptime(m[1], "%H:%M:%S.%f") + day  # noqa: DTZ007 (time of day only)
            # a jump back of hours is midnight, not a capture marker out of order
            if prev is not None and t < prev - timedelta(hours=12):
                day += timedelta(days=1)
                t += timedelta(days=1)
            prev = t
            yield t, m[2]


def session_gaps(texts: Iterable[str]) -> int:
    """apilogcap.py reconnect markers: a lost session or failed connect means a log gap, maybe a reboot."""
    return sum(
        "APILOGCAP SESSION LOST" in text or "APILOGCAP CONNECT FAILED" in text
        for text in texts
    )


def dbg_samples(texts: Iterable[str]) -> list[dict[str, int]]:
    """The fields of every instrument.py DBG state line."""
    return [
        {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", t)}
        for t in texts
        if "DBG state=" in t
    ]


# DBG state fields that only grow until a reboot (ring_max and over_max reset after every dump)
CUMULATIVE = (
    "taken",
    "notaken",
    "parks",
    "wr_ok",
    "wr_fail",
    "wr_timeout",
    "over_max_total",
    "over_events",
    "over_episodes",
    "over_longest_us",
)


def counter_resets(spk: list[dict[str, int]]) -> int:
    """DBG samples where a cumulative counter went down: a reboot reset them (0 without DBG lines)."""
    return sum(
        any(b[k] < a[k] for k in CUMULATIVE if k in a and k in b)
        for a, b in pairwise(spk)
    )


def gap_note(texts: list[str]) -> tuple[int, str]:
    """Capture gaps plus counter resets, and a note naming them as the likely cause of a failure."""
    gaps, resets = session_gaps(texts), counter_resets(dbg_samples(texts))
    return gaps + resets, (
        f"apilogcap reconnect markers {gaps}, counter resets {resets}"
        + (" (a capture gap or reboot is the likely cause)" if gaps or resets else "")
    )
