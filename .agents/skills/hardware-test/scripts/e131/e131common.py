"""Helpers shared by the e131 analyzers."""

import pathlib


def hms(s):
    """Seconds since midnight of an HH:MM:SS[.fff] stamp."""
    h, m, sec = s.split(":")
    return int(h) * 3600 + int(m) * 60 + float(sec)


def read_lines(path):
    return pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
