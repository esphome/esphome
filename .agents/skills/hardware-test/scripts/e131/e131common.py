"""Helpers shared by the e131 analyzers."""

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
