"""Reference Fujitsu AC encoder/decoder: a Python port of IRremoteESP8266 IRFujitsuAC (src/ir_Fujitsu.cpp/.h,
master as of 2026-11-29) for the ARRAH2E and ARREW4E long state codes and the 7 byte util codes.

Byte layout (LSB first on the wire): 0-4 14 63 00 10 10, 5 cmd (FE long / util cmd), 6 rest length (9),
7 protocol (0x30 ARRAH2E, 0x31 ARREW4E), 8 power:1 fahrenheit:1 temp:6, 9 mode:3 clean:1 timertype:2,
10 fan:3 -:1 swing:2, 11-13 timers, 14 bit 5 "unknown" (set by checkSum() for ARRAH2E/ARREB1E/ARRY4 only),
bit 7 outside quiet, 15 checksum = -(sum bytes 7..14). Util: byte 6 = ~byte 5.
Temp: ARREW4E (t - 8) * 2 (Celsius) or t - 44 (Fahrenheit flag); others (t - 16) * 4. IRremote assigns the float
to the bitfield, so it truncates; ESPHome rounds to its step first (round half away from zero), see quantize().
"""

import math

MODES = {"heat_cool": 0, "auto": 0, "cool": 1, "dry": 2, "fan_only": 3, "heat": 4}
FANS = {"auto": 0, "high": 1, "medium": 2, "low": 3, "quiet": 4}
SWINGS = {"off": 0, "vertical": 1, "horizontal": 2, "both": 3}
CMD_TURN_OFF = 0x02


def round_half_away(x: float) -> float:
    return math.floor(x + 0.5) if x >= 0 else math.ceil(x - 0.5)


def quantize(model: str, t: float) -> float:
    """What ESPHome sends for target t: clamp 16..30, then round to the model's step."""
    t = min(30.0, max(16.0, t))
    return round_half_away(t * 2) / 2 if model == "arrew4e" else round_half_away(t)


def temp_field(model: str, t: float, celsius: bool = True) -> int:
    """setTemp(): clamp then truncate into the 6 bit field."""
    if not celsius:
        return int(min(88.0, max(60.0, t)) - 44)
    t = min(30.0, max(16.0, t))
    return int((t - 8) * 2) if model == "arrew4e" else int((t - 16) * 4)


def get_temp(model: str, field: int, fahrenheit: bool = False) -> float:
    """getTemp()."""
    if model == "arrew4e":
        return field + 44 if fahrenheit else field / 2.0 + 8
    return field // 4 + 16  # integer division in IRremote: Temp / 4 on a uint bitfield


def checksum_long(b: list[int]) -> int:
    return (-sum(b[7:15])) & 0xFF


def encode_state(
    model: str,
    t: float,
    mode: str,
    fan: str,
    swing: str,
    power_on: bool,
    unknown_bit: bool | None = None,
    fahrenheit: bool = False,
) -> list[int]:
    """Long state code. unknown_bit None follows IRremote (set for arrah2e only); True forces 0x20 in byte 14,
    as the ARREW4E handset captures in esphome#23423 carry it."""
    b = [0] * 16
    b[0:7] = [0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09]
    b[7] = 0x31 if model == "arrew4e" else 0x30
    b[8] = (
        (temp_field(model, t, not fahrenheit) << 2)
        | (0x02 if fahrenheit else 0)
        | (0x01 if power_on else 0)
    )
    b[9] = MODES[mode]
    b[10] = FANS[fan] | (SWINGS[swing] << 4)
    if unknown_bit is None:
        unknown_bit = model != "arrew4e"
    b[14] = 0x20 if unknown_bit else 0
    b[15] = checksum_long(b)
    return b


def encode_util(cmd: int) -> list[int]:
    return [0x14, 0x63, 0x00, 0x10, 0x10, cmd, (~cmd) & 0xFF]


def decode(b: list[int], model: str) -> dict:
    """IRremote-style decode of a long or util code as MODEL (no protocol check, like ESPHome)."""
    if len(b) == 7:
        return {"util": b[5], "valid": b[6] == (~b[5]) & 0xFF}
    return {
        "protocol": b[7],
        "power": b[8] & 1,
        "fahrenheit": (b[8] >> 1) & 1,
        "temp": get_temp(model, b[8] >> 2, bool(b[8] & 2)),
        "mode": b[9] & 7,
        "clean": (b[9] >> 3) & 1,
        "fan": b[10] & 7,
        "swing": (b[10] >> 4) & 3,
        "valid": b[15] == checksum_long(b),
    }


def raw_to_bytes(
    timings: list[int], hdr=(3300, 1600), one=1200, zero=420, tol=0.3
) -> list[int] | None:
    """Raw dump (marks positive, spaces negative) to bytes, LSB first; None if no header."""
    i = 0
    while i + 1 < len(timings):
        if (
            abs(timings[i] - hdr[0]) < hdr[0] * tol
            and abs(-timings[i + 1] - hdr[1]) < hdr[1] * tol
        ):
            break
        i += 1
    else:
        return None
    i += 2
    bits = []
    while i + 1 < len(timings):
        sp = -timings[i + 1]
        if abs(sp - one) < one * tol:
            bits.append(1)
        elif abs(sp - zero) < zero * 0.6:
            bits.append(0)
        else:
            break
        i += 2
    return [
        sum(bits[k + j] << j for j in range(8))
        for k in range(0, len(bits) - len(bits) % 8, 8)
    ]


if __name__ == "__main__":
    # self check against the handset captures quoted in esphome#23423
    cap = [
        0x14,
        0x63,
        0x00,
        0x10,
        0x10,
        0xFE,
        0x09,
        0x31,
        0x81,
        0,
        0,
        0,
        0,
        0,
        0x20,
        0x2E,
    ]
    assert (
        encode_state("arrew4e", 24, "auto", "auto", "off", True, unknown_bit=True)
        == cap
    ), cap
    assert decode([*cap[:8], 0x84, *cap[9:15], 0x2B], "arrew4e")["temp"] == 24.5
    assert encode_util(CMD_TURN_OFF) == [0x14, 0x63, 0x00, 0x10, 0x10, 0x02, 0xFD]
    # IRremote's own ARRAH2E example in the header comment of fujitsu_general.h: auto auto 18 -> byte 8 = 0x21
    assert encode_state("arrah2e", 18, "auto", "auto", "off", True)[8] == 0x21
    print("self check ok")
