"""steps.py: Gree loopback step plans (esphome#23500). Kinds: climate (ent, mode, t, fan, swing, preset), switch
(sw, on), inject (raw timings, expect a Y RX state or "reject"), room (t, None = NaN), wait (s).

Plans: pr = YAA1FB8 TX sweep, long-idle RX injects, the other models' TX and the iFeel report phase; warn = YAA1FB8
TX and the iFeel warning phase; short = RX injects for a 30 ms receiver idle (short.yaml); base = the other models'
TX only (base.yaml)."""

from gree_ref import FIXED, checksum, frame_timings, yaa1fb8, yaa1fb8_timings

OTHER_TX = (
    "GEN TX",
    "YAN TX",
    "YAA TX",
    "YAC TX",
    "YAC1FB9 TX",
    "YB1FA TX",
    "YX1FF TX",
    "YAG TX",
    "YAW1F TX",
)
HORIZONTAL = ("YAA TX", "YAC TX", "YAC1FB9 TX", "YAG TX", "YAW1F TX", "GEN TX")
# models with a sleep preset; presets restore across reflashes, so their steps pin one
WITH_PRESET = ("YX1FF TX", "YAC1FB9 TX")


def cl(ent, mode, t=22, fan="auto", swing="off", preset=None, tag="", wait="y") -> dict:
    return {
        "kind": "climate",
        "ent": ent,
        "mode": mode,
        "t": t,
        "fan": fan,
        "swing": swing,
        "preset": preset,
        "tag": tag,
        "wait": wait,
    }


def sw(name: str, on: bool, tag: str, wait: str) -> dict:
    return {"kind": "switch", "sw": name, "on": on, "tag": tag, "wait": wait}


def room(t: float | None, tag: str) -> dict:
    return {"kind": "room", "t": t, "tag": tag}


def pause(sec: float, tag: str) -> dict:
    return {"kind": "wait", "s": sec, "tag": tag}


def yaa_tx() -> list[dict]:
    s = [
        cl("Y TX", m, 22, tag="mode")
        for m in ("cool", "heat", "dry", "fan_only", "heat_cool")
    ]
    s += [
        cl("Y TX", "cool", 24, f, tag="fan")
        for f in ("auto", "quiet", "low", "medium", "middle", "high")
    ]
    s.append(cl("Y TX", "cool", 24, "high", "vertical", tag="swing"))
    s.append(cl("Y TX", "cool", 24, "high", "off", tag="swing"))
    s += [cl("Y TX", "heat", t, "low", tag="temp") for t in (16, 30, 23)]
    s.append(cl("Y TX", "heat", 23, "low", preset="sleep", tag="sleep"))
    s.append(cl("Y TX", "heat", 23, "middle", "vertical", preset="sleep", tag="sleep"))
    s.append(cl("Y TX", "heat", 23, "low", preset="none", tag="sleep"))
    features = (
        ("Y Health", True),
        ("Y Light", False),
        ("Y XFan", True),
        ("Y Turbo", True),
        ("Y Turbo", False),
        ("Y XFan", False),
        ("Y Health", False),
        ("Y Light", True),
    )
    s += [sw(name, on, "feature", "y") for name, on in features]
    s.append(cl("Y TX", "off", tag="off"))
    return s


def others_tx() -> list[dict]:
    s = []
    for ent in OTHER_TX:
        horiz = ent in HORIZONTAL
        pz = "none" if ent in WITH_PRESET else None
        s.append(cl(ent, "cool", 22, "auto", "off", preset=pz, tag="other", wait="any"))
        s.append(
            cl(
                ent,
                "heat",
                26,
                "high",
                "both" if horiz else "vertical",
                preset=pz,
                tag="other",
                wait="any",
            )
        )
        s.append(
            cl(
                ent,
                "dry",
                18,
                "low",
                "horizontal" if horiz else "off",
                preset=pz,
                tag="other",
                wait="any",
            )
        )
        s.append(
            cl(
                ent,
                "fan_only",
                30,
                "medium",
                "vertical",
                preset=pz,
                tag="other",
                wait="any",
            )
        )
        if ent in WITH_PRESET:
            fan = "quiet" if ent == "YX1FF TX" else "low"
            s.append(
                cl(ent, "heat", 21, fan, "off", preset="sleep", tag="other", wait="any")
            )
        s.append(cl(ent, "off", tag="other", wait="any"))
    for name, on in (
        ("YAN Turbo", True),
        ("YAN Light", False),
        ("YAN Turbo", False),
        ("YAN Light", True),
    ):
        s.append(sw(name, on, "other", "any"))
    return s


def inj(raw, tag, expect) -> dict:
    return {
        "kind": "inject",
        "raw": [*raw, -1000],
        "tag": tag,
        "expect": expect,
        "wait": "y",
    }


def ws(b) -> list[int]:
    """Frame with its checksum fixed."""
    b = list(b)
    b[7] = (b[7] & 0x0F) | checksum(b)
    return b


def rx_long() -> list[dict]:
    """Combined captures (receiver idle above 40 ms)."""
    c4, s4 = yaa1fb8("heat", 22, "middle", False)
    c5, s5 = yaa1fb8("cool", 25, "high", True)
    cq, sq = yaa1fb8("dry", 19, "quiet", False)
    c3, _ = yaa1fb8("cool", 27, "high", False)
    badsum = list(s4)
    badsum[7] ^= 0x10
    return [
        inj(yaa1fb8_timings(c4, s4), "long: heat 22 fan 4", "heat/22/middle"),
        inj(
            yaa1fb8_timings(c5, s5),
            "long: cool 25 fan 5 swing",
            "cool/25/high/vertical",
        ),
        inj(yaa1fb8_timings(cq, sq), "long: dry 19 fan 1", "dry/19/quiet"),
        inj(yaa1fb8_timings(c4, s4), "long: heat 22 fan 4 again", "heat/22/middle"),
        inj(
            yaa1fb8_timings(c4, ws([s4[0], s4[1] + 1, s4[2], s4[3], 0, 0, s4[6], 0])),
            "long bad: second of another command",
            "reject",
        ),
        inj(
            yaa1fb8_timings(c4, ws([s4[0], s4[1], s4[2], s4[3], 0, 0, 0x20, 0])),
            "long bad: second fan 2 vs command fan 3+",
            "reject",
        ),
        inj(yaa1fb8_timings(c4, badsum), "long bad: second checksum", "reject"),
        inj(
            yaa1fb8_timings(c4, ws([s4[0], s4[1], s4[2], s4[3], 0, 0, 0x60, 0])),
            "long bad: second fan speed 6",
            "reject",
        ),
        inj(
            yaa1fb8_timings(c4, s4, [0, 0, 0, 0xA0, 0, 0, 0, 0x20]),
            "long bad: third A0->20",
            "reject",
        ),
        inj(
            yaa1fb8_timings(c4, s4, ws([0, 0, 0, 0xA0, 0, 0, 0x10, 0xA0])),
            "long bad: third not fixed",
            "reject",
        ),
        inj(
            frame_timings(c4) + [-40000] + frame_timings(s4),
            "long bad: third missing",
            "reject",
        ),
        inj(
            frame_timings(c3), "long: command alone (fan capped at 3)", "cool/27/medium"
        ),
        inj(
            yaa1fb8_timings(c5, s5),
            "long: cool 25 fan 5 again",
            "cool/25/high/vertical",
        ),
    ]


def rx_short() -> list[dict]:
    """Separate captures (receiver idle 30 ms): the same frames, plus the bad pieces on their own."""
    c4, s4 = yaa1fb8("heat", 22, "middle", False)
    c5, s5 = yaa1fb8("cool", 25, "high", True)
    badsum = list(s5)
    badsum[7] ^= 0x10
    return [
        inj(yaa1fb8_timings(c4, s4), "short: heat 22 fan 4", "heat/22/middle"),
        inj(
            yaa1fb8_timings(c5, s5),
            "short: cool 25 fan 5 swing",
            "cool/25/high/vertical",
        ),
        inj(yaa1fb8_timings(c4, s4), "short: heat 22 fan 4 again", "heat/22/middle"),
        inj(
            frame_timings(ws([s4[0], s4[1], s4[2], s4[3], 0, 0, 0x20, 0])),
            "short bad: second alone, fan 2 vs 3+",
            "reject",
        ),
        inj(
            frame_timings(ws([s4[0], s4[1], s4[2], s4[3], 0, 0, 0x60, 0])),
            "short bad: second alone, fan 6",
            "reject",
        ),
        inj(frame_timings(badsum), "short bad: second alone, bad checksum", "reject"),
        inj(
            frame_timings([0, 0, 0, 0xA0, 0, 0, 0, 0x20]),
            "short bad: third alone A0->20",
            "reject",
        ),
        inj(frame_timings(FIXED), "short: fixed third alone", "reject"),
        inj(
            frame_timings(s5),
            "short: second alone, fan 5 (matches command fan 3)",
            "heat/22/high",
        ),
        inj(
            yaa1fb8_timings(c5, s5),
            "short: cool 25 fan 5 again",
            "cool/25/high/vertical",
        ),
    ]


def ifeel() -> list[dict]:
    """Report values (rounding, clamping to 1..50, NaN) and the 30 s interval."""
    return [
        room(21.4, "room 21.4"),
        cl("YI TX", "cool", 24, "low", tag="ifeel on", wait="t"),
        pause(95, "periodic 21"),
        room(0.3, "room 0.3"),
        pause(32, "clamp low"),
        room(63.2, "room 63.2"),
        pause(32, "clamp high"),
        room(49.6, "room 49.6"),
        pause(32, "round 50"),
        room(None, "room NaN"),
        pause(65, "NaN periodic"),
        cl("YI TX", "heat", 23, "medium", tag="ifeel cmd NaN", wait="t"),
        room(19.5, "room 19.5"),
        pause(32, "after NaN"),
        cl("YI TX", "off", tag="ifeel off", wait="t"),
        pause(65, "off periodic"),
        cl(
            "YI TX", "heat_cool", 25, "high", "vertical", tag="ifeel on again", wait="t"
        ),
        cl("YI TX", "off", tag="ifeel off end", wait="t"),
    ]


def ifeel_warning() -> list[dict]:
    """Warning status: NaN while on sets it once, the next report clears it, off with NaN stays quiet, and off clears
    a set warning at the next interval."""
    return [
        room(21.4, "room 21.4"),
        cl("YI TX", "cool", 24, "low", tag="ifeel on", wait="t"),
        pause(32, "w2 report 21"),
        room(None, "w2 room NaN on"),
        pause(65, "w2 NaN on: one warning"),
        room(22.0, "w2 room 22"),
        pause(32, "w2 report clears"),
        cl("YI TX", "off", tag="w2 off", wait="t"),
        room(None, "w2 room NaN off"),
        pause(65, "w2 NaN off: quiet"),
        cl("YI TX", "heat", 23, "medium", tag="w2 on with NaN", wait="t"),
        pause(32, "w2 NaN on again"),
        cl("YI TX", "off", tag="w2 off with warning", wait="t"),
        pause(32, "w2 off, flag?"),
        room(20.0, "w2 room 20"),
        cl(
            "YI TX", "heat_cool", 25, "high", "vertical", tag="ifeel on again", wait="t"
        ),
        pause(32, "w2 periodic after on"),
        cl("YI TX", "off", tag="ifeel off end", wait="t"),
    ]


def plan(which: str) -> list[dict]:
    plans = {
        "pr": lambda: yaa_tx() + rx_long() + others_tx() + ifeel(),
        "warn": lambda: yaa_tx() + ifeel_warning(),
        "short": rx_short,
        "base": others_tx,
    }
    if which not in plans:
        raise SystemExit(f"unknown plan {which}; one of {', '.join(plans)}")
    return plans[which]()
