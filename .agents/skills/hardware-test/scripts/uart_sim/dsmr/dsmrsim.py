"""DSMR / P1 smart meter simulator: telegram builders, CRC16, Luxembourg (Smarty) AES-GCM frames, serial sender.

Library use (drive.py imports it):
  dsmr5(seq)            DSMR 5.0 telegram with gas (M-Bus 1) and water (M-Bus 2), valid CRC, CRLF lines
  dsmr4(seq)            the same with P1 version 42
  dsmr22(seq)           DSMR 2.2 telegram, no CRC ("!\r\n"), DSMR 2.2 multi-line gas value
  lux(seq)              Luxembourg plaintext (1-0:1.8.0), valid CRC
  bad_crc(t)            flips the CRC of a telegram
  pad_to(t, n)          adds a 0-0:96.13.0 message line so the telegram is exactly n bytes including the final CRLF
  lf_only(t)            replaces every CRLF with LF and recomputes the CRC
  encrypt(pt, key, ic)  DLMS frame: DB 08 systitle 82 len 30 ic ciphertext tag(12)
Command line (standalone meter):
  python dsmrsim.py PORT [--kind dsmr5|dsmr4|dsmr22|lux] [--baud 115200] [--7e1] [--key HEX] [--interval 1] [--count N]
"""

from __future__ import annotations

import argparse
import time

CRLF = "\r\n"


def crc16(data: bytes) -> int:
    """CRC-16/ARC (poly 0xA001 reflected, init 0) over '/' through '!', as DSMR 4/5 use."""
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def with_crc(body: str) -> bytes:
    """BODY runs from '/' through '!'; returns body + CRC + CRLF."""
    b = body.encode()
    return b + f"{crc16(b):04X}".encode() + b"\r\n"


def _lines(lines: list[str]) -> str:
    return "".join(line + CRLF for line in lines)


def _vals(seq: int) -> dict:
    return {
        "t1": 1234.567 + seq * 0.001,
        "t2": 2345.678 + seq * 0.002,
        "r1": 123.456 + seq * 0.001,
        "r2": 234.567,
        "p": 1.0 + (seq % 100) * 0.01,
        "v": 230.0 + (seq % 10) * 0.1,
        "gas": 1234.567 + seq * 0.001,
        "water": 456.789 + seq * 0.001,
        "lux": 9876.543 + seq * 0.001,
    }


def _clock(seq: int) -> str:
    """A valid YYMMDDhhmmssX time SEQ seconds after 10:00:00."""
    s = seq % 36000
    return f"261128{10 + s // 3600:02d}{s // 60 % 60:02d}{s % 60:02d}W"


def _dsmr5_body(seq: int, version: str, extra: list[str] | None = None) -> str:
    v = _vals(seq)
    lines = [
        "/ISK5\\2M550T-1012",
        "",
        f"1-3:0.2.8({version})",
        f"0-0:1.0.0({_clock(seq)})",
        "0-0:96.1.1(4530303434303037313331363530363137)",
        f"1-0:1.8.1({v['t1']:010.3f}*kWh)",
        f"1-0:1.8.2({v['t2']:010.3f}*kWh)",
        f"1-0:2.8.1({v['r1']:010.3f}*kWh)",
        f"1-0:2.8.2({v['r2']:010.3f}*kWh)",
        "0-0:96.14.0(0002)",
        f"1-0:1.7.0({v['p']:06.3f}*kW)",
        "1-0:2.7.0(00.000*kW)",
        "0-0:96.7.21(00010)",
        "0-0:96.7.9(00002)",
        "1-0:99.97.0(1)(0-0:96.7.19)(101208152415W)(0000000240*s)",
        "1-0:32.32.0(00000)",
        "1-0:32.36.0(00000)",
        f"1-0:32.7.0({v['v']:05.1f}*V)",
        "1-0:31.7.0(005*A)",
        f"1-0:21.7.0({v['p']:06.3f}*kW)",
        "1-0:22.7.0(00.000*kW)",
        "0-1:24.1.0(003)",
        "0-1:96.1.0(4730303339303031363532303530323136)",
        f"0-1:24.2.1(261128115500W)({v['gas']:09.3f}*m3)",
        "0-2:24.1.0(007)",
        "0-2:96.1.0(3232323241424344313233343536373839)",
        f"0-2:24.2.1(261128115500W)({v['water']:09.3f}*m3)",
    ]
    lines += extra or []
    return _lines(lines) + "!"


def dsmr5(seq: int = 0) -> bytes:
    return with_crc(_dsmr5_body(seq, "50"))


def dsmr4(seq: int = 0) -> bytes:
    return with_crc(_dsmr5_body(seq, "42"))


def lux(seq: int = 0) -> bytes:
    v = _vals(seq)
    lines = [
        "/Lux5\\253833635_A",
        "",
        "1-3:0.2.8(42)",
        f"0-0:1.0.0({_clock(seq)})",
        "0-0:42.0.0(53414731303330373030303330303030)",
        f"1-0:1.8.0({v['lux']:010.3f}*kWh)",
        "1-0:2.8.0(000000.000*kWh)",
        f"1-0:1.7.0({v['p']:06.3f}*kW)",
        "1-0:2.7.0(00.000*kW)",
        f"1-0:32.7.0({v['v']:05.1f}*V)",
        "0-1:24.1.0(003)",
        f"0-1:24.2.1(261128115500W)({v['gas']:09.3f}*m3)",
    ]
    return with_crc(_lines(lines) + "!")


def dsmr22(seq: int = 0) -> bytes:
    v = _vals(seq)
    lines = [
        "/ISk5\\2MT382-1004",
        "",
        "0-0:96.1.1(5A424556303035303933313937373132)",
        f"1-0:1.8.1({v['t1']:09.3f}*kWh)",
        f"1-0:1.8.2({v['t2']:09.3f}*kWh)",
        f"1-0:2.8.1({v['r1']:09.3f}*kWh)",
        f"1-0:2.8.2({v['r2']:09.3f}*kWh)",
        "0-0:96.14.0(0001)",
        f"1-0:1.7.0({v['p']:07.2f}*kW)",
        "1-0:2.7.0(0000.00*kW)",
        "0-0:17.0.0(0999.00*kW)",
        "0-0:96.3.10(1)",
        "0-0:96.13.1()",
        "0-0:96.13.0()",
        "0-1:24.1.0(3)",
        "0-1:96.1.0(3238303039303031303434303132303130)",
        "0-1:24.3.0(161107190000)(00)(60)(1)(0-1:24.2.1)(m3)",
        f"({v['gas']:09.3f})",
        "0-1:24.4.0(1)",
    ]
    return (_lines(lines) + "!" + CRLF).encode()


def bad_crc(t: bytes) -> bytes:
    i = t.rindex(b"!") + 1
    crc = int(t[i : i + 4], 16) ^ 0x5A5A
    return t[:i] + f"{crc:04X}".encode() + t[i + 4 :]


def body_of(t: bytes) -> bytes:
    return t[: t.rindex(b"!") + 1]


def _has_crc(t: bytes) -> bool:
    return len(t) - t.rindex(b"!") - 1 == 6


def pad_to(t: bytes, n: int) -> bytes:
    """Insert a 0-0:96.13.0(<digits>) line before '!' so the result is exactly N bytes long (CRC + CRLF kept)."""
    has_crc = _has_crc(t)
    body = body_of(t)[:-1].decode()
    base = len(body) + len("0-0:96.13.0()\r\n") + 1 + (6 if has_crc else 2)
    k = n - base
    if k < 0:
        raise ValueError(f"telegram too long for {n}: {base}")
    body += f"0-0:96.13.0({'3' * k})\r\n!"
    out = with_crc(body) if has_crc else (body + CRLF).encode()
    assert len(out) == n, (len(out), n)
    return out


def lf_only(t: bytes) -> bytes:
    has_crc = _has_crc(t)
    body = body_of(t).replace(b"\r\n", b"\n")
    if has_crc:
        return body + f"{crc16(body):04X}".encode() + b"\n"
    return body + b"\n"


def encrypt(pt: bytes, key_hex: str, ic: int, systitle: bytes = b"SAG12345") -> bytes:
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM

    nonce = systitle + ic.to_bytes(4, "big")
    ct_tag = AESGCM(bytes.fromhex(key_hex)).encrypt(nonce, pt, None)
    ct, tag = ct_tag[:-16], ct_tag[-16:-4]
    total = 5 + len(ct) + 12
    return (
        bytes([0xDB, 0x08])
        + systitle
        + bytes([0x82])
        + total.to_bytes(2, "big")
        + b"\x30"
        + ic.to_bytes(4, "big")
        + ct
        + tag
    )


def open_port(port: str, baud: int, seven_e1: bool):
    import serial

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, baud, 0
    if seven_e1:
        s.bytesize, s.parity = serial.SEVENBITS, serial.PARITY_EVEN
    s.dtr = False  # no reset through the devkit auto-reset circuit
    s.rts = False
    s.open()
    # a clean run-mode reset: opening the port can leave an ESP8266 devkit in download mode
    s.rts = True
    time.sleep(0.1)
    s.rts = False
    return s


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument(
        "--kind", default="dsmr5", choices=["dsmr5", "dsmr4", "dsmr22", "lux"]
    )
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--7e1", dest="seven", action="store_true")
    ap.add_argument("--key", help="AES-128 key (hex) to send encrypted frames")
    ap.add_argument("--interval", type=float, default=1.0)
    ap.add_argument("--count", type=int, default=0)
    a = ap.parse_args()
    s = open_port(a.port, a.baud, a.seven)
    time.sleep(2)  # firmware startup after the reset
    gen = {"dsmr5": dsmr5, "dsmr4": dsmr4, "dsmr22": dsmr22, "lux": lux}[a.kind]
    seq = 0
    while a.count == 0 or seq < a.count:
        t = gen(seq)
        s.write(encrypt(t, a.key, seq + 1) if a.key else t)
        seq += 1
        time.sleep(a.interval)


if __name__ == "__main__":
    main()
