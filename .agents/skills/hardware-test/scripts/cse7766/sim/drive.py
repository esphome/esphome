"""Drive a gen.py build: the host plays the CSE7766 on the board's USB serial bridge (4800 8E1 into UART0 RX).

drive.py NAME PORT OUT_JSON [--stream SECONDS]  (NAME.local is reached over the API; API_KEY selects Noise)
Each case writes its bytes after a 1 s idle gap (over the parser's 500 ms reset), then waits 1.2 s and records which
tagged frames the device parsed (FRAME V= log lines, in order), the cse7766 warning lines and the warn flag.
`expect` is what a parser that loses nothing valid should report. The stream writes frames back to back at line rate.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import math
import pathlib
import random
import re
import sys
import time

HERE = pathlib.Path(__file__).resolve()
sys.path[:0] = [str(HERE.parent), str(HERE.parents[2])]
from apiconn import connect, log_text, stop_event  # noqa: E402
import csesim as c  # noqa: E402

F = c.frame


def X(tag: int) -> bytes:
    """A frame with 0x55 and 0x5A bytes all through its payload (V = tag)."""
    return F(
        tag,
        vcycle=0x00555A,
        vcoeff=tag * 0x00555A,
        ccoeff=0x5A5A55,
        ccycle=0x55A5A5,
        cf=0x5A55,
    )


def F_ck(tag: int, ck: int) -> bytes:
    """A valid frame whose checksum byte is CK (the CF pulse count is varied to get it)."""
    for cf in range(65536):
        if (f := F(tag, cf=cf))[23] == ck:
            return f
    raise ValueError(ck)


def cases() -> list[tuple[str, list, list[int]]]:
    rng = random.Random(23506)
    g_plain = bytes(rng.choice([0x00, 0x12, 0x34, 0x99, 0xC3, 0x7E]) for _ in range(40))
    g_hdr = bytes(
        rng.choice([0x55, 0x5A, 0xF0, 0xF2, 0xAA, 0x00, 0x12]) for _ in range(40)
    )
    return [
        (
            "baseline_5_frames",
            [b"".join(F(t) for t in range(101, 106))],
            list(range(101, 106)),
        ),
        (
            "repeated_0x55_before_frame",
            [b"\x55" + F(201) + F(202) + F(203)],
            [201, 202, 203],
        ),
        ("double_0x55_0x55_before_frame", [b"\x55\x55" + F(206) + F(207)], [206, 207]),
        (
            "cut_12_bytes_then_full",
            [F(301)[:12] + F(302) + F(303) + F(304)],
            [302, 303, 304],
        ),
        (
            "cut_2_bytes_header_only_then_full",
            [F(311)[:2] + F(312) + F(313)],
            [312, 313],
        ),
        (
            "cut_3_bytes_0x55_0x5A_0x01_then_full",
            [b"\x55\x5a\x01" + F(316) + F(317)],
            [316, 317],
        ),
        (
            "cut_23_bytes_no_checksum_then_full",
            [F(321)[:23] + F(322) + F(323)],
            [322, 323],
        ),
        ("cut_20_bytes_then_full", [F(331)[:20] + F(332) + F(333)], [332, 333]),
        (
            "payload_0x55_0x5A_aligned",
            [b"".join(X(t) for t in range(401, 406))],
            list(range(401, 406)),
        ),
        (
            "cut_then_payload_0x55_0x5A",
            [X(411)[:10] + X(412) + X(413) + X(414)],
            [412, 413, 414],
        ),
        ("cut_17_then_payload_0x55_0x5A", [X(421)[:17] + X(422) + X(423)], [422, 423]),
        (
            "garbage_plain_then_frames",
            [g_plain + F(501) + F(502) + F(503)],
            [501, 502, 503],
        ),
        (
            "garbage_header_bytes_then_frames",
            [g_hdr + F(511) + F(512) + F(513)],
            [511, 512, 513],
        ),
        (
            "bad_checksum_frame_then_full",
            [F(521)[:23] + bytes([F(521)[23] ^ 0xFF]) + F(522) + F(523)],
            [522, 523],
        ),
        # a header byte lost at a gap, a lone 0x5A, a headless frame
        (
            "a_0x55_gap600ms_headless_frame_then_full",
            [b"\x55", 0.6, F(701)[1:] + F(702) + F(703)],
            [702, 703],
        ),
        ("b_lone_0x5A_then_frames", [b"\x5a" + F(711) + F(712)], [711, 712]),
        (
            "b_garbage_with_0x5A_no_0x55_then_frames",
            [bytes([0x12, 0x5A, 0x34, 0x00, 0x5A, 0x99]) + F(721) + F(722)],
            [721, 722],
        ),
        ("b_headless_frame_then_full", [F(731)[1:] + F(732) + F(733)], [732, 733]),
        # a checksum of 0x55 must not stand in for the next frame's lost first header byte
        (
            "c_checksum_0x55_then_0xAA_frame_missing_first_byte",
            [F_ck(741, 0x55) + F(742, h1=0xAA)[1:] + F(743)],
            [741, 743],
        ),
        (
            "c_checksum_0x55_then_0x55_frame_missing_first_byte",
            [F_ck(751, 0x55) + F(752)[1:] + F(753)],
            [751, 753],
        ),
        (
            "tail_baseline_5_frames",
            [b"".join(F(t) for t in range(901, 906))],
            list(range(901, 906)),
        ),
    ]


class Dev:
    def __init__(self) -> None:
        self.logs: list[tuple[float, str]] = []

    def on_log(self, msg) -> None:
        self.logs.append((time.monotonic(), log_text(msg)))

    def since(self, t0: float) -> list[str]:
        return [x for t, x in self.logs if t >= t0]


def summarize(lines: list[str]) -> dict:
    tags = [
        float(m.group(1))
        for x in lines
        if (m := re.search(r"FRAME V=(-?[0-9.]+|-?inf|nan)", x))
    ]
    warn = [
        x.split("]: ", 1)[-1] if "]: " in x else x
        for x in lines
        if ("[W]" in x or "[E]" in x) and "cse7766" in x
    ]
    flags = [
        int(m.group(1))
        for x in lines
        if (m := re.search(r"CNT frames=\d+ warn=(\d)", x))
    ]
    return {"tags": tags, "warn": warn, "warn_flags": flags}


def dups(got: list[int], expect: list[int]) -> list[int]:
    """Expected tags reported more often than expected: a frame parsed twice."""
    return sorted(t for t in set(got) if t in expect and got.count(t) > expect.count(t))


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("name")
    ap.add_argument("port")
    ap.add_argument("out")
    ap.add_argument("--stream", type=int, default=60)
    a = ap.parse_args()
    s = c.open_port(a.port)
    dev = Dev()
    lost, on_stop = stop_event()
    cli = await connect(f"{a.name}.local", tries=90, on_stop=on_stop)
    info = await cli.device_info()
    cli.subscribe_logs(dev.on_log, log_level=5)  # DEBUG
    await asyncio.sleep(3)

    def write(b: bytes) -> None:
        s.write(b)
        s.flush()

    results = []
    for name, steps, expect in cases():
        await asyncio.sleep(1.0)
        t0 = time.monotonic()
        for st in steps:
            if isinstance(st, float):
                await asyncio.sleep(st)
            else:
                await asyncio.to_thread(write, st)
        await asyncio.sleep(1.2)
        r = summarize(dev.since(t0))
        # a misaligned frame can log V=inf or nan; keep it as an extra
        got = [int(round(v)) for v in r["tags"] if math.isfinite(v)]
        odd = [str(v) for v in r["tags"] if not math.isfinite(v)]
        res = {
            "case": name,
            "expect": expect,
            "got": got,
            "lost": [t for t in expect if t not in got],
            "extra": [t for t in got if t not in expect] + odd,
            "dup": dups(got, expect),
            "warn_lines": r["warn"],
            "warn_flags": r["warn_flags"],
        }
        print(json.dumps(res), flush=True)
        results.append(res)

    stream_t0 = None

    def save() -> None:
        with pathlib.Path(a.out).open("w", encoding="utf-8") as fh:
            json.dump(
                {
                    "name": a.name,
                    "compiled": info.compilation_time,
                    "link_lost": lost.is_set(),
                    "stream_t0": stream_t0,
                    "results": results,
                },
                fh,
                indent=1,
            )
        with (
            pathlib.Path(a.out)
            .with_name(pathlib.Path(a.out).stem + "-logs.txt")
            .open("w", encoding="utf-8") as fh
        ):
            fh.writelines(f"{t:.3f} {x}\n" for t, x in dev.logs)

    save()  # the cases survive a failed stream
    # steady stream
    await asyncio.sleep(6)
    if not (cnts := [x for x in dev.logs if "CNT frames=" in x[1]]):
        sys.exit("no CNT frames= line before the stream")
    cnt0 = cnts[-1]
    t0 = stream_t0 = time.monotonic()
    sent = 0
    while time.monotonic() - t0 < a.stream:
        await asyncio.to_thread(write, F(1000 + sent % 8000))
        sent += 1
    dt = time.monotonic() - t0
    await asyncio.sleep(6)
    r = summarize(dev.since(t0))
    cnt1 = [x for x in dev.logs if "CNT frames=" in x[1]][-1]
    n = lambda x: int(re.search(r"frames=(\d+)", x[1]).group(1))  # noqa: E731
    res = {
        "case": f"stream_{a.stream}s",
        "sent": sent,
        "fps": round(sent / dt, 2),
        "frame_lines": len(r["tags"]),
        "device_counter_delta": n(cnt1) - n(cnt0),
        "warn_lines": len(r["warn"]),
        "warn_sample": r["warn"][:3],
        "warn_flags": r["warn_flags"],
    }
    print(json.dumps(res), flush=True)
    results.append(res)
    save()
    if lost.is_set():
        sys.exit(
            "API connection lost during the run: missing frames may be a link failure (link_lost in OUT)"
        )
    await cli.disconnect()
    s.close()


if __name__ == "__main__":
    asyncio.run(main())
