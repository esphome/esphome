"""Replay the "OP" lines of a norsim run into an expected chip image and compare region CRCs.

usage: norreplay.py LOG [MEM_SIZE]
Prints the expected r1/r2 CRC after each case's OP lines next to the device's MEMCRC/DRVCRC lines and exits 1 on
a mismatch, when the log has no CRC lines or when it has no ALLDONE line (a cut-short run). The image starts
erased (0xFF) at case 0 (a fresh start); p_fs (64 KiB .. 1 MiB + 64 KiB) is left out.
"""

from pathlib import Path
import re
import sys
import zlib

FS_LO, FS_HI = 16 * 4096, 272 * 4096
OP_RE = re.compile(r"OP ([PCE]) ([0-9A-F]{6}) (\d+)(?: (\d+))?")
CRC_RE = re.compile(r"(MEMCRC|DRVCRC) c(\d+) r1=([0-9A-F]{8}) r2=([0-9A-F]{8})")
CASE_RE = re.compile(r"CASE (\d+) start")


def pat(a: int, seed: int) -> int:
    """Same byte pattern as norrun.hpp pat()."""
    return ((a ^ (a >> 8) ^ (a >> 16)) * 13 + seed * 101 + (a >> 3)) & 0xFF


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    size = int(sys.argv[2]) if len(sys.argv) > 2 else 8 * 1024 * 1024
    img = bytearray(b"\xff" * size)
    bad = compared = 0
    done = False
    for line in (
        Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        # the file log tail echoed to serial may hold old OP and CASE lines
        if "LOGTAIL" in line:
            continue
        done = done or "ALLDONE" in line
        if m := CASE_RE.search(line):
            if m.group(1) == "0":
                img = bytearray(b"\xff" * size)
        elif m := OP_RE.search(line):
            kind, addr, n = m.group(1), int(m.group(2), 16), int(m.group(3))
            if kind == "E":
                img[addr : addr + n * 4096] = b"\xff" * (n * 4096)
            else:
                v = int(m.group(4))
                for i in range(n):
                    img[addr + i] &= v if kind == "C" else pat(addr + i, v)
        elif m := CRC_RE.search(line):
            r1 = zlib.crc32(img[0:FS_LO])
            r2 = zlib.crc32(img[FS_HI:size])
            d1, d2 = int(m.group(3), 16), int(m.group(4), 16)
            ok = r1 == d1 and r2 == d2
            bad += not ok
            compared += 1
            print(
                f"{m.group(1)} c{m.group(2)} device r1={d1:08X} r2={d2:08X} expected r1={r1:08X} r2={r2:08X} "
                f"{'MATCH' if ok else 'MISMATCH'}"
            )
    if not compared:
        print("REPLAY no MEMCRC/DRVCRC lines found")
        return 1
    if not done:
        print("REPLAY no ALLDONE line: the run did not finish")
        return 1
    print("REPLAY", "OK" if bad == 0 else f"{bad} MISMATCH")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
