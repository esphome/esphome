"""HLK-LD2451 frame builder (protocol V1.03 layout, direction 0x01 = approaching as on real radars).

python3 frames.py                 prints the frames used by ld2451sim.hpp as hex
from frames import data_frame, T  builds frames for a host-side or UART feeder
"""

from typing import NamedTuple

DATA_HEADER = bytes([0xF4, 0xF3, 0xF2, 0xF1])
DATA_FOOTER = bytes([0xF8, 0xF7, 0xF6, 0xF5])
CMD_HEADER = bytes([0xFD, 0xFC, 0xFB, 0xFA])
CMD_FOOTER = bytes([0x04, 0x03, 0x02, 0x01])


class T(NamedTuple):
    angle: int  # degrees, sent + 0x80
    dist: int  # m
    approaching: bool  # direction byte 0x01
    speed: int  # km/h, unsigned on the wire
    snr: int


def data_frame(targets: list[T], alarm: bool = False) -> bytes:
    body = bytes([len(targets), int(alarm)])
    for t in targets:
        body += bytes(
            [(t.angle + 0x80) & 0xFF, t.dist, int(t.approaching), t.speed, t.snr]
        )
    return DATA_HEADER + len(body).to_bytes(2, "little") + body + DATA_FOOTER


def idle_frame() -> bytes:
    """What an idle radar sends about every 1.4 s: empty payload."""
    return DATA_HEADER + b"\x00\x00" + DATA_FOOTER


def ack(payload: bytes) -> bytes:
    return CMD_HEADER + len(payload).to_bytes(2, "little") + payload + CMD_FOOTER


ACK_ENABLE = ack(bytes([0xFF, 0x01, 0x00, 0x00, 0x01, 0x00, 0x40, 0x00]))
ACK_END = ack(bytes([0xFE, 0x01, 0x00, 0x00]))
# Captures quoted in esphome#23330: the datasheet example and a car approaching 28 m out
DATASHEET = bytes.fromhex("F4F3F2F1110003018A28003C158A1E013C0F765F003C0FF8F7F6F5")
CAR_APPROACHING = bytes.fromhex("F4F3F2F1070001017F1C011EFFF8F7F6F5")


def decode(frame: bytes) -> list[tuple[int, int, int, int]]:
    """(angle, distance, signed speed, snr) per target, as the ld2451 hub publishes them."""
    n = int.from_bytes(frame[4:6], "little")
    p = frame[6 : 6 + n]
    if n == 0:
        return []
    out = []
    for i in range(p[0]):
        a, d, direction, s, snr = p[2 + 5 * i : 7 + 5 * i]
        out.append((a - 0x80, d, -s if direction == 1 else s, snr))
    return out


if __name__ == "__main__":
    five = [
        T(1, 11, True, 10, 1),
        T(-2, 22, True, 20, 2),
        T(3, 33, False, 30, 3),
        T(-4, 44, True, 0, 4),
        T(5, 55, False, 50, 5),
    ]
    two = [T(-20, 1, True, 120, 255), T(20, 100, False, 120, 0)]
    for name, f in [
        ("idle", idle_frame()),
        ("car", CAR_APPROACHING),
        ("datasheet", DATASHEET),
        ("two", data_frame(two)),
        ("five", data_frame(five)),
        ("six (skipped)", data_frame(five + [T(6, 66, True, 60, 6)])),
        ("ack enable", ACK_ENABLE),
        ("ack end", ACK_END),
    ]:
        print(f"{name:14} {f.hex(' ').upper()}")
        if f[:4] == DATA_HEADER and len(f) <= 37:
            print(f"{'':14} {decode(f)}")
