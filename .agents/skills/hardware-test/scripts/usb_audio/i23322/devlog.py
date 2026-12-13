"""Read an apilogcap.py capture: (datetime, text) for every stamped line."""

from collections.abc import Iterator
from datetime import datetime
from pathlib import Path
import re

STAMP = re.compile(r"^\[(\d\d:\d\d:\d\d\.\d{3})\](.*)")


def lines(path: str) -> Iterator[tuple[datetime, str]]:
    for raw in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if m := STAMP.match(raw):
            yield datetime.strptime(m[1], "%H:%M:%S.%f"), m[2]  # noqa: DTZ007 (time of day only)
