"""Helpers shared by the e131 analyzers."""

import itertools
import pathlib

_first = []


def hms(s):
    """Seconds of an HH:MM:SS[.fff] stamp; a stamp an hour before the first one seen is taken as after midnight."""
    h, m, sec = s.split(":")
    t = int(h) * 3600 + int(m) * 60 + float(sec)
    _first[:] = _first or [t]
    return t + 86400 if t < _first[0] - 3600 else t


def read_lines(path):
    return pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()


def sum_gap(stamps, a, b):
    """Longest stretch of [a, b) without a SUM line; the monitor logs one a second, so a long one is a lost capture."""
    pts = [a, *(t for t in stamps if a <= t < b), *([b] if b != float("inf") else [])]
    return max((y - x for x, y in itertools.pairwise(pts)), default=float("inf"))
