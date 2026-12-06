"""Modbus RTU server on the board's USB serial bridge (UART0) for esphome#23519: mbsim.py PORT SECONDS OUT.jsonl

Checks every request CRC with a bitwise reference, answers FC03/FC04 with unique register values per response
(value = (seq*4 + offset) & 0x7fff, | 0x8000 for FC04). Every 6th response gets a flipped CRC byte, every 13th a
flipped data byte with the old CRC; both must be dropped by the device. One JSON line per request/response.
"""

import json
from pathlib import Path
import sys
import time

import serial


def crc16(d: bytes, crc: int = 0xFFFF) -> int:
    for b in d:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def main() -> None:
    port, secs, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.dtr, s.rts = port, 9600, 0.02, False, False
    s.open()
    buf = bytearray()
    seq = 0
    synced = False
    end = time.time() + secs
    with Path(out).open("w", encoding="utf-8") as f:

        def log(**kw) -> None:
            kw["t"] = round(time.time(), 3)
            f.write(json.dumps(kw) + "\n")
            f.flush()

        while time.time() < end:
            buf += s.read(64)
            while len(buf) >= 8:
                if buf[0] != 1 or buf[1] not in (3, 4):
                    del buf[0]
                    continue
                req = bytes(buf[:8])
                good = crc16(req) == 0
                if not good:
                    if synced:
                        log(ev="req_bad_crc", hex=req.hex())
                    del buf[0]
                    continue
                synced = True
                del buf[:8]
                fc, start, count = (
                    req[1],
                    int.from_bytes(req[2:4], "big"),
                    int.from_bytes(req[4:6], "big"),
                )
                seq += 1
                vals = [
                    ((seq * 4 + i) & 0x7FFF) | (0x8000 if fc == 4 else 0)
                    for i in range(count)
                ]
                pdu = bytes([1, fc, 2 * count]) + b"".join(
                    v.to_bytes(2, "big") for v in vals
                )
                frame = bytearray(pdu + crc16(pdu).to_bytes(2, "little"))
                kind = "good"
                if seq % 6 == 0:
                    frame[-2] ^= 0x01
                    kind = "bad_crc"
                elif seq % 13 == 0:
                    frame[3] ^= 0x10
                    kind = "bad_data"
                s.write(frame)
                log(
                    ev="resp",
                    seq=seq,
                    fc=fc,
                    start=start,
                    count=count,
                    kind=kind,
                    vals=vals,
                    req=req.hex(),
                )
    s.close()


if __name__ == "__main__":
    main()
