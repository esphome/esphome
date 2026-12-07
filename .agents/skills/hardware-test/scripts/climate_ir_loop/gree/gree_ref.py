"""gree_ref.py: YAA1FB8 reference encoder and Gree raw decoder for the esphome#23500 loopback test.

IRremoteESP8266 IRGreeAC has no YAA1FB8 model; bytes 0-4 and the checksum follow its GreeProtocol layout
(Mode:3 Power:1 Fan:2 SwingAuto:1 Sleep:1 | Temp:4 timer | TimerHours:4 Turbo Light ModelA(=health) Xfan |
0101 unknown + F bits | SwingV:4 SwingH:3 | DisplayTemp:2 IFeel:1 ... WiFi:1 | - | Sum:4<<4), and byte 5 (0xC0),
the second message and the iFeel report follow the YAA1FB8 remote captures in the PR."""

import math

MODE = {"off": None, "heat_cool": 0, "cool": 1, "dry": 2, "fan_only": 3, "heat": 4}
SPEED = {"auto": 0, "quiet": 1, "low": 2, "medium": 3, "middle": 4, "high": 5}
FIXED = [0, 0, 0, 0xA0, 0, 0, 0, 0xA0]


def checksum(b):
    s = 10 + sum(x & 0xF for x in b[:4]) + sum(x >> 4 for x in b[4:7])
    return (s & 0xF) << 4


def yaa1fb8(mode, temp, fan, swing_v, sleep=False, feats=0, ifeel=False):
    """Command and second message. feats bit 0 turbo, 1 light, 2 health, 3 xfan."""
    m = MODE[mode]
    speed = SPEED[fan]
    b = [0] * 8
    b[0] = (
        (0 if m is None else (m | 0x08))
        | (min(speed, 3) << 4)
        | (0x40 if swing_v else 0)
        | (0x80 if sleep else 0)
    )
    b[1] = min(max(round(temp), 16), 30) - 16
    b[2] = (feats & 0xF) << 4
    b[3] = 0x50
    b[4] = 1 if swing_v else 0
    b[5] = 0xC0 | (0x04 if ifeel and m is not None else 0)
    b[7] = checksum(b)
    s = [b[0], b[1], b[2], 0x70 | (b[3] & 0xF), 0, 0, speed << 4, 0]
    s[7] = checksum(s)
    return b, s


def report(room):
    """iFeel report for a room temperature (rounded, clamped to 1..50), or None for None and NaN (no report)."""
    if room is None or math.isnan(room):
        return None
    return [int(min(max(room, 1), 50) + 0.5), 0xA5]


def _bit_timings(b):
    return [
        t for x in b for k in range(8) for t in (620, -1600 if x >> k & 1 else -540)
    ]


def frame_timings(b):
    """write_frame() of the component: 9000 header, 4 bytes, 010, gap, 4 bytes, mark."""
    return [
        9000,
        -4500,
        *_bit_timings(b[:4]),
        *(620, -540, 620, -1600, 620, -540, 620, -19980),
        *_bit_timings(b[4:]),
        620,
    ]


def report_timings(r):
    return [6000, -3000, *_bit_timings(r), 620]


def yaa1fb8_timings(cmd, second, third=FIXED, rep=None):
    """The three messages 40 ms apart, and the iFeel report rep 200 ms later."""
    t = [
        *frame_timings(cmd),
        -40000,
        *frame_timings(second),
        -40000,
        *frame_timings(third),
    ]
    return t + [-200000, *report_timings(rep)] if rep else t


def near(v, ref, tol=0.25, abs_tol=200):
    return abs(abs(v) - ref) <= max(ref * tol, abs_tol)


def decode_raw(raw):
    """Split a raw capture into messages: ('gree', 8 bytes, header_space, msg_space) or ('report', 2 bytes) and the
    long spaces between them ('gap', us). Unknown pieces come back as ('?', index)."""
    n = len(raw)

    def bits(i, count):
        v = []
        for _ in range(count):
            if i + 1 >= n or not near(raw[i], 620) or raw[i + 1] >= 0:
                return None, i
            v.append(1 if abs(raw[i + 1]) > 1000 else 0)
            i += 2
        return v, i

    def tobytes(v):
        return [sum(v[j * 8 + k] << k for k in range(8)) for j in range(len(v) // 8)]

    def closed(j):
        return j < n and near(raw[j], 620)

    def message(i):
        """The message starting at raw[i] and the index after it, or None."""
        if i + 1 >= n:
            return None
        if near(raw[i], 9000, 0.15):
            a, j = bits(i + 2, 32)
            sep, j = bits(j, 3) if a else (None, j)
            if sep != [0, 1, 0] or j + 1 >= n or not near(raw[j], 620):
                return None
            c, k = bits(j + 2, 32)
            if c and closed(k):
                return ("gree", tobytes(a + c), -raw[i + 1], -raw[j + 1]), k + 1
        elif near(raw[i], 6000, 0.15) and near(raw[i + 1], 3000, 0.2):
            a, j = bits(i + 2, 16)
            if a and closed(j):
                return ("report", tobytes(a)), j + 1
        return None

    out, i = [], 0
    while i < n:
        if raw[i] < 0:
            if raw[i] < -25000:
                out.append(("gap", -raw[i]))
            i += 1
        elif raw[i] > 0 and (m := message(i)):
            out.append(m[0])
            i = m[1]
        else:
            out.append(("?", i))
            i += 1
    return out


def hx(b: list[int]) -> str:
    return " ".join(f"{x:02X}" for x in b)


def items_str(items: list) -> str:
    """decode_raw() items as text: command bytes, 'R' report bytes, '~N.Nms' gaps, '?'."""
    text = {
        "gree": lambda it: hx(it[1]),
        "report": lambda it: "R " + hx(it[1]),
        "gap": lambda it: f"~{it[1] / 1000:.1f}ms",
    }
    return " / ".join(text.get(it[0], lambda _: "?")(it) for it in items)
