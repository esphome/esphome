"""Replay the "OP" lines of a norsim run into an expected chip image and compare region CRCs.

usage: norreplay.py LOG [MEM_SIZE]
Prints the expected r1/r2 CRC after each case's OP lines next to the device's MEMCRC/DRVCRC lines and exits 1 on
a mismatch, when the log has no CRC lines, when it has no ALLDONE line (a cut-short run), or when the run
reported a crash or a failed check (ALLDONE crashes/total_fails above 0 or a "RES ... FAIL" line), when the
"CASE <n> start" lines are not 0, 1, 2, ... in order (a second case 0 is a reset that restarted the run), or when an
OP line runs past MEM_SIZE or lacks its seed. The image starts erased (0xFF) at case 0; p_fs (64 KiB .. 1 MiB +
64 KiB) is left out.
"""

from pathlib import Path
import re
import sys
import zlib

FS_LO, FS_HI = 16 * 4096, 272 * 4096
OP_RE = re.compile(r"OP ([PCE]) ([0-9A-F]{6}) (\d+)(?: (\d+))?")
CRC_RE = re.compile(r"(MEMCRC|DRVCRC) c(\d+) r1=([0-9A-F]{8}) r2=([0-9A-F]{8})")
CASE_RE = re.compile(r"CASE (\d+) start")
DONE_RE = re.compile(r"ALLDONE crashes=(\d+) total_fails=(\d+)")
FAIL_RE = re.compile(r"RES c\d+ (\S+) FAIL")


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
    done = None
    res_fails: list[str] = []
    cases: list[int] = []
    for line in (
        Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        # the file log tail echoed to serial may hold old OP and CASE lines
        if "LOGTAIL" in line:
            continue
        if m := DONE_RE.search(line):
            done = (int(m.group(1)), int(m.group(2)))
        elif m := FAIL_RE.search(line):
            res_fails.append(m.group(1))
        elif m := CASE_RE.search(line):
            cases.append(int(m.group(1)))
            if cases[-1] != len(cases) - 1:
                print(f"REPLAY FAIL: CASE start order {cases}: a reset broke the run")
                return 1
            if cases[-1] == 0:
                img = bytearray(b"\xff" * size)
        elif m := OP_RE.search(line):
            kind, addr, n = m.group(1), int(m.group(2), 16), int(m.group(3))
            length = n * 4096 if kind == "E" else n
            if addr + length > size:
                print(f"REPLAY FAIL: past the {size} byte image: {line.strip()}")
                return 1
            if kind != "E" and m.group(4) is None:
                print(f"REPLAY FAIL: {kind} line without its seed: {line.strip()}")
                return 1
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
    if done is None:
        print("REPLAY no ALLDONE line: the run did not finish")
        return 1
    problems = []
    if bad:
        problems.append(f"{bad} CRC MISMATCH")
    if res_fails:
        problems.append(f"{len(res_fails)} RES FAIL lines ({' '.join(res_fails)})")
    if done != (0, 0):
        problems.append(f"ALLDONE crashes={done[0]} total_fails={done[1]}")
    print("REPLAY", "FAIL: " + "; ".join(problems) if problems else "OK")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
