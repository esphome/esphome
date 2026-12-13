"""CSE7766 frame builder (esphome#23506). The host plays the chip: 24-byte frames at 4800 8E1.

[0] state (0x55 ok, 0xFx error bits, 0xAA not calibrated), [1] 0x5A, [2..19] six 24-bit big-endian registers
(voltage coeff/cycle, current coeff/cycle, power coeff/cycle), [20] adj (0x10 power, 0x20 current, 0x40 voltage),
[21..22] CF pulse count, [23] sum(bytes[2..22]) & 0xFF. ESPHome: V = vcoeff/vcycle, I = ccoeff/ccycle,
P = pcoeff/pcycle. A frame is tagged by its voltage: vcoeff = tag * 1000, vcycle = 1000 gives V = tag exactly,
unless vcycle is given (to put 0x55/0x5A bytes in the payload), then V = vcoeff/vcycle.
"""

from __future__ import annotations

import serial


def frame(
    tag: int,
    *,
    vcycle: int = 1000,
    vcoeff: int | None = None,
    ccoeff: int = 16695,
    ccycle: int = 16695,
    pcoeff: int = 5425000,
    pcycle: int = 54250,
    adj: int = 0x70,
    cf: int = 0,
    h1: int = 0x55,
) -> bytes:
    b = bytearray([h1, 0x5A])
    for x in (
        vcoeff if vcoeff is not None else tag * 1000,
        vcycle,
        ccoeff,
        ccycle,
        pcoeff,
        pcycle,
    ):
        assert 0 <= x < 1 << 24, x
        b += x.to_bytes(3, "big")
    b += bytes([adj]) + cf.to_bytes(2, "big")
    b.append(sum(b[2:]) & 0xFF)
    assert len(b) == 24
    return bytes(b)


def volt(f: bytes) -> float:
    return int.from_bytes(f[2:5], "big") / int.from_bytes(f[5:8], "big")


def open_port(port: str) -> serial.Serial:
    s = serial.Serial()
    s.port, s.baudrate, s.bytesize, s.parity, s.stopbits = (
        port,
        4800,
        8,
        serial.PARITY_EVEN,
        1,
    )
    s.timeout, s.dtr, s.rts = 0.05, False, False
    s.open()
    return s
