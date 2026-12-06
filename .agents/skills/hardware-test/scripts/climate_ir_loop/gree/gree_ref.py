"""gree_ref.py: YAA1FB8 reference encoder and Gree raw decoder for the esphome#23500 loopback test.

IRremoteESP8266 IRGreeAC has no YAA1FB8 model; bytes 0-4 and the checksum follow its GreeProtocol layout
(Mode:3 Power:1 Fan:2 SwingAuto:1 Sleep:1 | Temp:4 timer | TimerHours:4 Turbo Light ModelA(=health) Xfan |
0101 unknown + F bits | SwingV:4 SwingH:3 | DisplayTemp:2 IFeel:1 ... WiFi:1 | - | Sum:4<<4), and byte 5 (0xC0),
the second message and the iFeel report follow the YAA1FB8 remote captures in the PR."""

MODE = {"off": None, "heat_cool": 0, "cool": 1, "dry": 2, "fan_only": 3, "heat": 4}
SPEED = {"auto": 0, "quiet": 1, "low": 2, "medium": 3, "middle": 4, "high": 5}
SPEED_NAME = {v: k for k, v in SPEED.items()}
MODE_NAME = {0: "heat_cool", 1: "cool", 2: "dry", 3: "fan_only", 4: "heat"}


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


FIXED = [0, 0, 0, 0xA0, 0, 0, 0, 0xA0]


def report(t):
    return [t, 0xA5]


def frame_timings(b, yac1fb9_spacing=True, closing=True):
    """write_frame() of the component: 9000 header, 4 bytes, 010, gap, 4 bytes, mark."""
    hs, ms = (4500, 19980) if yac1fb9_spacing else (4000, 19000)
    t = [9000, -hs]
    for i, x in enumerate(b):
        for k in range(8):
            t += [620, -1600 if x >> k & 1 else -540]
        if i == 3:
            t += [620, -540, 620, -1600, 620, -540, 620, -ms]
    t.append(620)
    return t


def report_timings(r):
    t = [6000, -3000]
    for x in r:
        for k in range(8):
            t += [620, -1600 if x >> k & 1 else -540]
    t.append(620)
    return t


def yaa1fb8_timings(cmd, second, third=FIXED):
    return (
        frame_timings(cmd)
        + [-40000]
        + frame_timings(second)
        + [-40000]
        + frame_timings(third)
    )


def near(v, ref, tol=0.25, abs_tol=200):
    return abs(abs(v) - ref) <= max(ref * tol, abs_tol)


def decode_raw(raw):
    """Split a raw capture into messages: ('gree', 8 bytes, header_space, msg_space) or ('report', 2 bytes) and the
    long spaces between them ('gap', us). Unknown pieces come back as ('?', index)."""
    out, i, n = [], 0, len(raw)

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

    while i < n:
        v = raw[i]
        if v > 0 and near(v, 9000, 0.15):
            hs = -raw[i + 1]
            a, j = bits(i + 2, 32)
            if a is None:
                out.append(("?", i))
                i += 1
                continue
            sep, j = bits(j, 3)
            if sep != [0, 1, 0] or not near(raw[j], 620):
                out.append(("?", i))
                i += 1
                continue
            gs = -raw[j + 1]
            c, j = bits(j + 2, 32)
            if c is None or j >= n or not near(raw[j], 620):
                out.append(("?", i))
                i += 1
                continue
            out.append(("gree", tobytes(a + c), hs, gs))
            i = j + 1
        elif (
            v > 0 and near(v, 6000, 0.15) and i + 1 < n and near(raw[i + 1], 3000, 0.2)
        ):
            a, j = bits(i + 2, 16)
            if a is None or j >= n or not near(raw[j], 620):
                out.append(("?", i))
                i += 1
                continue
            out.append(("report", tobytes(a)))
            i = j + 1
        elif v < 0:
            if -v > 25000:
                out.append(("gap", -v))
            i += 1
        else:
            out.append(("?", i))
            i += 1
    return out
