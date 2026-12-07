"""model.py: Python models of the cse7766 parser from before esphome#23506 and three FrameReader versions from esphome#23506, run over
drive.py's cases, to predict which tagged frames each should report. A 1 s idle precedes each case and a float step
is an idle gap; a gap of 500 ms or more resets the parser on the next byte.

Models: `old` (the byte state machine dev had before esphome#23506; dev now matches `fr_final`), `fr` (FrameReader<23, 0x5A>, the byte before 0x5A is the first header byte),
`fr_hdr` (also refuses a 0x5A whose previous byte is no valid first header byte, and forgets it at a gap),
`fr_final` (also forgets the previous byte after a good frame, so its checksum never stands in for a lost header).
"""

import drive


def ok1(b: int) -> bool:
    """A valid first header byte: 0x55 ok, 0xFx error bits, 0xAA not calibrated."""
    return b == 0x55 or (b >> 4) == 0xF or b == 0xAA


def volt(d: list[int], off: int) -> int:
    return round(
        int.from_bytes(bytes(d[off : off + 3]), "big")
        / int.from_bytes(bytes(d[off + 3 : off + 6]), "big")
    )


class Old:
    def __init__(self) -> None:
        self.buf, self.i, self.out, self.warn = [0] * 24, 0, [], 0

    def gap(self) -> None:
        self.i = 0

    def feed(self, b: int) -> None:
        i = self.i
        self.buf[i] = b
        good = ok1(b) if i == 0 else (b == 0x5A if i == 1 else True)
        if i == 23 and sum(self.buf[2:23]) & 0xFF != b:
            self.warn += 1
            good = False
        if not good:
            self.i = 0
            return
        if i == 23:
            self.i = 0
            self.out.append(volt(self.buf, 2))
            return
        self.i = i + 1


class FrameReader:
    """FrameReader<23, 0x5A>: 0x5A starts a frame, 23 bytes complete it; resync() rescans a rejected frame."""

    def __init__(self) -> None:
        self.buf, self.pos = [0] * 23, 0

    def feed(self, c: int) -> list[int] | None:
        if self.pos < 1 and c != 0x5A:
            return None
        self.buf[self.pos] = c
        self.pos += 1
        if self.pos < 23:
            return None
        self.pos = 0
        return self.buf

    def resync(self) -> None:
        b = self.buf[:]
        self.pos = 0
        for x in b[1:23]:
            self.feed(x)


class Fr:
    def __init__(self, hdr_check: bool, forget_after_frame: bool) -> None:
        self.r, self.prev, self.h1, self.out, self.warn = FrameReader(), 0, 0, [], 0
        self.hdr_check, self.forget_after_frame = hdr_check, forget_after_frame

    def gap(self) -> None:
        self.r.pos = 0
        if self.hdr_check:
            self.prev = 0

    def feed(self, b: int) -> None:
        f = self.r.feed(b)
        prev, self.prev = self.prev, b
        if f is None:
            if self.r.pos == 1:
                if self.hdr_check and not ok1(prev):
                    self.r.pos = 0
                    return
                self.h1 = prev
            return
        if ok1(self.h1):
            if sum(f[1:22]) & 0xFF == f[22]:
                if self.forget_after_frame:
                    self.prev = 0
                self.out.append(volt(f, 1))
                return
            self.warn += 1
        rej = f[:]
        self.r.resync()
        if self.r.pos:
            self.h1 = rej[22 - self.r.pos]


MODELS = {
    "old": Old,
    "fr": lambda: Fr(False, False),
    "fr_hdr": lambda: Fr(True, False),
    "fr_final": lambda: Fr(True, True),
}

for name, steps, expect in drive.cases():
    print(f"{name:45s} expect {expect}")
    for label, make in MODELS.items():
        p = make()
        p.gap()
        for st in steps:
            if isinstance(st, float):
                if st >= 0.5:
                    p.gap()
            else:
                for b in st:
                    p.feed(b)
        print(f"   {label:8s} {p.out} w{p.warn}")
