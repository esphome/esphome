"""uartenc.py FRAME...: reference UART encoding of CEC frames (hex bytes joined by ':'), two CEC bits per UART byte."""

import sys

T = [0x8C, 0xEC, 0x8F, 0xEF]


def enc(frame: list[int]) -> list[int]:
    out = []
    for i, b in enumerate(frame):
        block = (b << 2) | (0x2 if i == len(frame) - 1 else 0) | 1
        out.extend(
            T[(block >> (2 * pair)) & 3] for pair in range(2 if i == 0 else 4, -1, -1)
        )
    return out


def enc_hex(frame: str) -> str:
    return ":".join(f"{x:02X}" for x in enc([int(x, 16) for x in frame.split(":")]))


if __name__ == "__main__":
    for f in sys.argv[1:]:
        print(f, enc_hex(f))
