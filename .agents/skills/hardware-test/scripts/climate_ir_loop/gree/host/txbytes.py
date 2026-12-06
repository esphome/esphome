"""txbytes.py DUMP [FILTER]: print the bytes of every TX line of a zz_dump_test.cpp dump (Gree command frames, iFeel
reports and long gaps), for a quick look or a diff between two trees' dumps."""

import pathlib
import sys

MARK = 620


def bits(raw: list[int], i: int) -> tuple[list[int], int]:
    out = []
    while i + 1 < len(raw) and raw[i] == MARK and -2000 < raw[i + 1] < 0:
        out.append(1 if raw[i + 1] == -1600 else 0)
        i += 2
    return out, i


def frames(raw: list[int]) -> list[str]:
    out, i = [], 0
    while i < len(raw):
        v = raw[i]
        if v in (9000, 6000):
            bb, i = bits(raw, i + 2)
            if v == 9000:
                # 32 bits, the 010 separator, the message space, then 32 more bits
                second, i = bits(raw, i + 2)
                bb = bb[:32] + second[:32]
            by = [
                sum(bb[j * 8 + k] << k for k in range(8)) for j in range(len(bb) // 8)
            ]
            out.append(" ".join(f"{x:02X}" for x in by))
        else:
            if v < -30000:
                out.append(f"gap{-v // 1000}")
            i += 1
    return out


with pathlib.Path(sys.argv[1]).open(encoding="utf-8") as f:
    for line in f:
        if not line.startswith("TX") or (len(sys.argv) > 2 and sys.argv[2] not in line):
            continue
        head, _, raw = line.partition(":")
        print(head.strip(), "|", " / ".join(frames([int(x) for x in raw.split()])))
