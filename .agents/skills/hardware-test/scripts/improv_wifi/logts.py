"""Shared reader for the analyzers: OUT.ts lines (host seconds, log text) with ANSI colours stripped."""

import pathlib
import re


def read_ts(path: str) -> list[tuple[float, str]]:
    out = []
    with pathlib.Path(path).open(encoding="utf-8", errors="replace") as f:
        out.extend(
            (float(m[1]), m[2])
            for line in f
            if (m := re.match(r"\s*([\d.]+) (.*)", re.sub(r"\x1b\[[0-9;]*m", "", line)))
        )
    return out
