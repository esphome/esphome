"""Read an apilogcap.py capture: (datetime, text) for every stamped line."""

from collections.abc import Iterator
from datetime import datetime, timedelta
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


def session_gaps(path: str) -> int:
    """apilogcap.py reconnect markers: a lost session or failed connect means a log gap, maybe a reboot."""
    return sum(
        "APILOGCAP SESSION LOST" in text or "APILOGCAP CONNECT FAILED" in text
        for _, text in lines(path)
    )
