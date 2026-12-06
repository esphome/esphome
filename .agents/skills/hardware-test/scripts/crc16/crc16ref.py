"""Expected CRCV/CRCC lines for crc16test.hpp, from a bitwise model of esphome's crc16/crc16be and from crcmod.

crc16ref.py            print the expected lines
crc16ref.py LOG...     compare the CRCV/CRCC lines in each log, print per-variant match counts
"""

from pathlib import Path
import re
import sys


def crc16_bit(
    d: bytes,
    crc: int = 0xFFFF,
    rpoly: int = 0xA001,
    refin: bool = False,
    refout: bool = False,
) -> int:
    if refin:
        crc ^= 0xFFFF
    for b in d:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ rpoly if crc & 1 else crc >> 1
    return crc ^ 0xFFFF if refout else crc


def crc16be_bit(
    d: bytes,
    crc: int = 0,
    poly: int = 0x1021,
    refin: bool = False,
    refout: bool = False,
) -> int:
    if refin:
        crc ^= 0xFFFF
    for b in d:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ poly if crc & 0x8000 else crc << 1) & 0xFFFF
    return crc ^ 0xFFFF if refout else crc


# (le, init, poly, refin, refout); le polys are the reflected forms of 0x8005 (a001) and 0x1021 (8408)
VARIANTS = [
    (True, 0xFFFF, 0xA001, False, False),
    (True, 0x0000, 0xA001, False, False),
    (True, 0x1234, 0xA001, False, False),
    (True, 0xFFFF, 0xA001, True, False),
    (True, 0xFFFF, 0xA001, False, True),
    (True, 0xFFFF, 0xA001, True, True),
    (True, 0xFFFF, 0x8408, False, False),
    (True, 0x0000, 0x8408, False, False),
    (True, 0xFFFF, 0x8408, True, False),
    (True, 0xFFFF, 0x8408, False, True),
    (True, 0xFFFF, 0x8408, True, True),
    (True, 0x1D0F, 0x8408, True, True),
    (False, 0x0000, 0x1021, False, False),
    (False, 0xFFFF, 0x1021, False, False),
    (False, 0x1D0F, 0x1021, False, False),
    (False, 0x0000, 0x1021, True, False),
    (False, 0x0000, 0x1021, False, True),
    (False, 0x1D0F, 0x1021, True, True),
    (False, 0x0000, 0x8005, False, False),
]
FULL = {0xA001: 0x18005, 0x8408: 0x11021, 0x1021: 0x11021, 0x8005: 0x18005}


def bitwise(v: tuple, d: bytes) -> int:
    le, init, poly, ri, ro = v
    return (crc16_bit if le else crc16be_bit)(d, init, poly, ri, ro)


def via_crcmod(v: tuple, d: bytes) -> int:
    import crcmod  # only for the reference check, so mbsim.py runs without it

    le, init, poly, ri, ro = v
    xo = 0xFFFF if ro else 0
    # crcmod XORs the initial value with xorOut before the first byte
    f = crcmod.mkCrcFun(FULL[poly], init ^ (0xFFFF if ri else 0) ^ xo, le, xo)
    return f(d)


def inputs() -> tuple[list[tuple[str, bytes]], bytes]:
    pat = bytes((i * 7 + 3) & 0xFF for i in range(1100))
    x, r = 0x12345678, bytearray()
    for _ in range(1024):
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        r.append(x & 0xFF)
    return [
        ("empty", b""),
        ("b1", b"\xa5"),
        ("b4", b"\xde\xad\xbe\xef"),
        ("check9", b"123456789"),
        ("seq256", bytes(range(256))),
        ("pat3", pat[:3]),
        ("pat7", pat[:7]),
        ("pat255", pat[:255]),
        ("pat257", pat[:257]),
        ("rand1k", bytes(r)),
        ("rand1k_off1", bytes(r[1:1022])),
    ], bytes(r)


def expected() -> tuple[dict[str, list[int]], list[int]]:
    ins, r = inputs()
    out = {}
    for name, d in ins:
        a = [bitwise(v, d) for v in VARIANTS]
        b = [via_crcmod(v, d) for v in VARIANTS]
        assert a == b, (name, a, b)
        out[name] = a
    chain = [crc16_bit(r), crc16be_bit(r), crc16_bit(r, 0xFFFF, 0x8408)]
    # catalogue checks: MODBUS, KERMIT, X-25, XMODEM, IBM-3740
    c9 = out["check9"]
    assert (c9[0], c9[7], c9[9], c9[12], c9[13]) == (
        0x4B37,
        0x2189,
        0x906E,
        0x31C3,
        0x29B1,
    ), [hex(x) for x in c9]
    return out, chain


def main() -> None:
    exp, chain = expected()
    if len(sys.argv) == 1:
        for k, v in exp.items():
            print("CRCV", k, " ".join(f"{x:04X}" for x in v))
        print("CRCC", " ".join(f"{x:04X}" for x in chain))
        return
    for path in sys.argv[1:]:
        got: dict[str, set[tuple[int, ...]]] = {}
        chains = set()
        for line in (
            Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
        ):
            if m := re.search(r"CRCV (\S+) ((?:[0-9A-F]{4} ?){19})", line):
                got.setdefault(m[1], set()).add(tuple(int(x, 16) for x in m[2].split()))
            elif m := re.search(
                r"CRCC ([0-9A-F]{4}) ([0-9A-F]{4}) ([0-9A-F]{4})", line
            ):
                chains.add(tuple(int(x, 16) for x in m.groups()))
        ok = bad = 0
        for name, want in exp.items():
            sets = got.get(name, set())
            for tup in sets:
                for g, w in zip(tup, want, strict=True):
                    ok += g == w
                    bad += g != w
            if len(sets) != 1:
                print(f"{path}: {name}: {len(sets)} distinct result sets")
        missing = [n for n in exp if n not in got]
        print(
            f"{path}: inputs={len(got)}/{len(exp)} missing={missing} values ok={ok} bad={bad} "
            f"chain={'ok' if chains == {tuple(chain)} else chains}"
        )


if __name__ == "__main__":
    main()
