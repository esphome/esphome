"""Helpers shared by the e131 analyzers."""

import itertools
import pathlib
import re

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


def reboots(lines):
    """Host stamps where the SUM t= (device millis) went backwards: a reboot short enough to pass the gap check."""
    out, last = [], -1
    for line in lines:
        if m := re.match(r"\[(\d\d:\d\d:\d\d\.\d+)\].*SUM t=(\d+)", line):
            if int(m[2]) < last:
                out.append(m[1])
            last = int(m[2])
    return out
