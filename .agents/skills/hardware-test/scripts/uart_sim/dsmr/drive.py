"""Drive a dm<board><kind><tree> DSMR test build: the host is the meter on the board's USB serial bridge.

drive.py NAME PORT KIND OUT_JSON [--soak SECONDS] [--host ADDRESS]
KIND a, b or c (see gen.py). The port is opened with DTR/RTS low and one RTS reset pulse (a plain open can leave
an ESP8266 devkit in download mode), and kept open: writes are the meter,
reads are the P1 out copy from the telegram on_value lambda. States and logs come over the API (plaintext).
Each case records the telegram states published in its window, the P1 out bytes and the sensor states.
"""

from __future__ import annotations

import argparse
import asyncio
import collections
import json
import pathlib
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))
from apiconn import connect, log_text, stop_event  # noqa: E402
import dsmrsim as d  # noqa: E402

KEY = "00112233445566778899AABBCCDDEEFF"
OTHER_KEY = "FFEEDDCCBBAA99887766554433221100"
HEAP = ("heap_free", "heap_min", "heap_block", "loop_stack_free")


class Port:
    def __init__(self, port: str, baud: int, seven: bool) -> None:
        self.s = d.open_port(port, baud, seven)
        self.rx = bytearray()
        self.lock = threading.Lock()
        self.run = True
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        while self.run:
            b = self.s.read(4096)
            if b:
                with self.lock:
                    self.rx += b
            else:
                time.sleep(0.005)

    def mark(self) -> int:
        with self.lock:
            return len(self.rx)

    def since(self, m: int) -> bytes:
        with self.lock:
            return bytes(self.rx[m:])

    def write(self, b: bytes) -> None:
        self.s.write(b)
        self.s.flush()


class Dev:
    def __init__(self) -> None:
        self.states: list[tuple[float, str, object]] = []
        self.logs: list[tuple[float, str]] = []
        self.names: dict[int, str] = {}

    def on_state(self, st) -> None:
        name = self.names.get(st.key, str(st.key))
        v = getattr(st, "state", None)
        self.states.append((time.monotonic(), name, v))

    def on_log(self, msg) -> None:
        self.logs.append((time.monotonic(), log_text(msg)))

    def logs_since(self, t0: float, needle: str) -> list[str]:
        return [x for t, x in self.logs if t >= t0 and needle in x]


def lens_of(tg_logs: list[str]) -> list[int]:
    """The published telegram lengths from the on_value 'TG len=' log lines."""
    return [int(x.split("TG len=")[1].split()[0]) for x in tg_logs]


def split(out: bytes, lens: list[int]) -> list[bytes]:
    """P1 out cut into the published values."""
    pieces, i = [], 0
    for n in lens:
        pieces.append(out[i : i + n])
        i += n
    return pieces


def esc(b: bytes | str) -> str:
    if isinstance(b, str):
        b = b.encode()
    return b.decode("latin-1").replace("\r", "\\r").replace("\n", "\\n")


async def case(
    dev: Dev,
    port: Port,
    name: str,
    sends: list[tuple[float, bytes]],
    settle: float,
    expect: list[bytes] | None = None,
) -> dict:
    """SENDS: (delay before write, bytes). EXPECT: the telegrams the PR should publish (for the summary only)."""
    t0, m = time.monotonic(), port.mark()
    sent, due = b"", t0
    for delay, b in sends:
        # delays run from the previous write's start, so slow writes at 9600 baud do not stretch the interval
        due += delay
        await asyncio.sleep(max(0.0, due - time.monotonic()))
        await asyncio.to_thread(port.write, b)
        sent += b
    await asyncio.sleep(settle)
    # the telegram text sensor is internal by default (no API state): the on_value lambda logs each value's length
    # and tail and writes the value to P1 out, so the P1 out bytes are the published values byte for byte
    tgl = dev.logs_since(t0, "TG len=")
    lens = lens_of(tgl)
    out = port.since(m)
    r = {
        "case": name,
        "sent_len": len(sent),
        "published": len(lens),
        "published_lens": lens,
        "p1out_len": len(out),
        "p1out_matches_lens": len(out) == sum(lens),
        "p1out_head": esc(out[:40]),
        "p1out_tail": esc(out[-24:]),
        "crc_mismatch_logs": len(dev.logs_since(t0, "CRC mismatch")),
        "parse_fail_logs": len(dev.logs_since(t0, "Failed to parse")),
        "overflow_logs": len(dev.logs_since(t0, "overflow")),
        "dsmr_logs": [
            x for x in dev.logs_since(t0, "[dsmr") if "Telegram content" not in x
        ][:16],
        "pin_high_logs": len(
            [x for x in dev.logs_since(t0, "[dsmr") if "pin to 1" in x]
        ),
        "tg_logs": tgl,
        "pub_offsets_s": [
            round(t - t0, 2) for t, x in dev.logs if t >= t0 and "TG len=" in x
        ],
    }
    r["pieces"] = classify(out, lens, [b for _, b in sends] + (expect or []))
    if expect is not None:
        r["expect_count"] = len(expect)
        r["p1out_equals_expected"] = out == b"".join(expect)
        r["p1out_equals_expected_without_crlf"] = out == b"".join(
            e[:-2] for e in expect
        )
    r["sensors"] = [
        (round(t - t0, 2), n, v)
        for t, n, v in dev.states
        if t >= t0 and n != "telegram" and n not in HEAP
    ]
    keys = [
        "case",
        "published",
        "published_lens",
        "p1out_len",
        "p1out_matches_lens",
        "p1out_tail",
        "crc_mismatch_logs",
        "overflow_logs",
        "parse_fail_logs",
        "pieces",
    ] + (
        ["p1out_equals_expected", "p1out_equals_expected_without_crlf"]
        if expect is not None
        else []
    )
    print(json.dumps({k: r[k] for k in keys}), flush=True)
    return r


def classify(out: bytes, lens: list[int], sent: list[bytes]) -> list[str]:
    """Split P1 out by the logged lengths; name each piece by how it relates to a telegram that was sent."""
    res = []
    for p in split(out, lens):
        if p in sent:
            res.append("exact")
        elif any(x.endswith(b"\r\n") and p == x[:-2] for x in sent):
            res.append("without_final_crlf")
        elif any(b"!" in x and p == x[: x.rindex(b"!") + 1] for x in sent):
            res.append("up_to_bang_only")
        else:
            res.append("other")
    return res


def no_crlf(t: bytes) -> bytes:
    assert t.endswith(b"\r\n")
    return t[:-2]


async def run_a(dev: Dev, port: Port, soak: int) -> list[dict]:
    R = []
    tg = [d.dsmr5(s) for s in range(5)]
    R.append(await case(dev, port, "valid_dsmr5_x5", [(1.2, t) for t in tg], 2.0, tg))
    bad = d.bad_crc(d.dsmr5(100))
    R.append(await case(dev, port, "bad_crc_x2", [(1.2, bad), (1.2, bad)], 2.0, []))
    for i in range(3):
        a, b = d.dsmr5(200 + 2 * i), d.dsmr5(201 + 2 * i)
        # only the first is published (README, known behaviour)
        R.append(await case(dev, port, f"back_to_back_{i}", [(1.2, a + b)], 2.0, [a]))
    t = d.dsmr5(300)
    R.append(
        await case(
            dev,
            port,
            "split_3_chunks",
            [(1.2, t[:100]), (0.3, t[100:500]), (0.3, t[500:])],
            2.0,
            [t],
        )
    )
    t = d.dsmr5(301)
    R.append(
        await case(
            dev,
            port,
            "crc_then_crlf_1s_later",
            [(1.2, no_crlf(t)), (1.0, b"\r\n")],
            2.0,
            [t],
        )
    )
    t1, t2 = d.dsmr5(302), d.dsmr5(303)
    R.append(
        await case(
            dev, port, "no_crlf_then_next", [(1.2, no_crlf(t1)), (1.2, t2)], 2.0, [t2]
        )
    )
    for n in (898, 899, 900, 901, 902, 903):
        t = d.pad_to(d.dsmr5(400 + n), n)
        R.append(
            await case(
                dev,
                port,
                f"length_{n}_of_900",
                [(1.2, t)],
                2.0,
                [t] if n <= 900 else [],
            )
        )
    t = d.dsmr5(410)
    R.append(await case(dev, port, "normal_after_overflow", [(1.2, t)], 2.0, [t]))
    lf = d.lf_only(d.dsmr5(500))
    R.append(
        await case(dev, port, "lf_only_lines_x2", [(1.2, lf), (1.2, lf)], 2.0, None)
    )
    t = d.dsmr5(600)
    R.append(
        await case(
            dev, port, "noise_before_start", [(1.2, b"\x00\xffzz!12\r\n" + t)], 2.0, [t]
        )
    )
    if soak:
        R.append(await soak_run(dev, port, soak, lambda s: d.dsmr5(1000 + s)))
    return R


async def run_b(dev: Dev, port: Port, soak: int) -> list[dict]:
    R = []
    # request_interval 3s: send each kind at 1 s for 8 s; every published telegram must be one of the sent ones
    for name, gen in (
        ("dsmr22_no_crc", d.dsmr22),
        ("dsmr4_crc_with_crc_check_off", d.dsmr4),
    ):
        tg = [gen(s) for s in range(8)]
        r = await case(dev, port, name, [(1.0, t) for t in tg], 2.0, None)
        R.append(r)
    lf = [d.lf_only(d.dsmr22(s)) for s in range(8)]
    R.append(
        await case(dev, port, "dsmr22_lf_only_lines", [(1.0, t) for t in lf], 2.0, None)
    )
    tg = [d.dsmr22(50 + s) for s in range(16)]
    r = await case(
        dev,
        port,
        "request_interval_3s_16_telegrams_1s",
        [(1.0, t) for t in tg],
        2.0,
        None,
    )
    R.append(r)
    if soak:
        R.append(await soak_run(dev, port, soak, lambda s: d.dsmr22(1000 + s)))
    return R


async def run_c(dev: Dev, port: Port, soak: int) -> list[dict]:
    R = []
    pts = [d.lux(s) for s in range(4)]
    R.append(
        await case(
            dev,
            port,
            "encrypted_lux_x4",
            [(1.2, d.encrypt(p, KEY, 10 + i)) for i, p in enumerate(pts)],
            2.0,
            pts,
        )
    )
    p = no_crlf(d.lux(20))
    R.append(
        await case(
            dev,
            port,
            "encrypted_plaintext_without_final_crlf_x2",
            [(1.2, d.encrypt(p, KEY, 30)), (1.2, d.encrypt(p, KEY, 31))],
            2.0,
            [],  # dsmr_parser needs the final CRLF inside the decrypted telegram
        )
    )
    p = d.bad_crc(d.lux(40))
    R.append(
        await case(
            dev,
            port,
            "encrypted_bad_crc_x2",
            [(1.2, d.encrypt(p, KEY, 40)), (1.2, d.encrypt(p, KEY, 41))],
            2.0,
            [],
        )
    )
    pts = [d.dsmr5(50 + s) for s in range(2)]
    R.append(
        await case(
            dev,
            port,
            "encrypted_dsmr5_mbus_x2",
            [(1.2, d.encrypt(p, KEY, 50 + i)) for i, p in enumerate(pts)],
            2.0,
            pts,
        )
    )
    p = d.lux(60)
    R.append(
        await case(
            dev,
            port,
            "encrypted_wrong_key",
            [(1.2, d.encrypt(p, OTHER_KEY, 60))],
            2.0,
            [],
        )
    )
    if soak:
        R.append(
            await soak_run(
                dev,
                port,
                soak,
                lambda s: d.encrypt(d.lux(1000 + s), KEY, 1000 + s),
                plain=lambda s: d.lux(1000 + s),
            )
        )
    return R


async def soak_run(dev: Dev, port: Port, seconds: int, gen, plain=None) -> dict:
    t0, m = time.monotonic(), port.mark()
    sent = []
    s = 0
    while time.monotonic() - t0 < seconds:
        b = gen(s)
        await asyncio.to_thread(port.write, b)
        sent.append(plain(s) if plain else b)
        s += 1
        await asyncio.sleep(max(0.0, t0 + s - time.monotonic()))
    await asyncio.sleep(3)
    lens = lens_of(dev.logs_since(t0, "TG len="))
    out = port.since(m)
    pieces = split(out, lens)
    exact = set(sent)
    sset = exact | {x[:-2] for x in sent}
    index = {x[:-2]: i for i, x in enumerate(sent)} | {x: i for i, x in enumerate(sent)}
    order = [index[p] for p in pieces if p in index]
    unmatched = len(pieces) - len(order)
    heap = {k: [v for t, n, v in dev.states if n == k and t >= t0] for k in HEAP}
    r = {
        "case": f"soak_{seconds}s_1_per_s",
        "sent": len(sent),
        "published": len(lens),
        "pieces_exact_sent_with_crlf": sum(p in exact for p in pieces),
        "pieces_sent_without_crlf": sum(p in sset and p not in exact for p in pieces),
        "p1out_matches_lens": len(out) == sum(lens),
        "p1out_len": len(out),
        "pieces_unmatched": unmatched,
        # None (unknown) when a publication matches no sent telegram
        "duplicates": None if unmatched else len(order) - len(set(order)),
        "in_send_order": None if unmatched else order == sorted(order),
        "heap": {
            k: [min(v), max(v), v[0], v[-1]] if v else None for k, v in heap.items()
        },
        "sensor_updates": collections.Counter(
            n for t, n, _ in dev.states if t >= t0 and n not in HEAP
        ),
    }
    print(json.dumps(r), flush=True)
    return r


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("name")
    ap.add_argument("port")
    ap.add_argument("kind", choices="abc")
    ap.add_argument("out")
    ap.add_argument("--soak", type=int, default=0)
    ap.add_argument("--host", help="device address (default NAME.local)")
    a = ap.parse_args()
    baud, seven = (9600, True) if a.kind == "b" else (115200, False)
    port = Port(a.port, baud, seven)
    dev = Dev()
    lost, on_stop = stop_event()
    cli = await connect(a.host or f"{a.name}.local", tries=60, on_stop=on_stop)
    info = await cli.device_info()
    if info.name != a.name:
        sys.exit(f"connected to {info.name}, expected {a.name}")
    ents, _ = await cli.list_entities_services()
    dev.names = {e.key: e.name for e in ents}
    cli.subscribe_logs(dev.on_log, log_level=6)  # VERBOSE
    cli.subscribe_states(dev.on_state)
    await asyncio.sleep(3)
    m = port.mark()
    await asyncio.sleep(1)
    idle_junk = len(port.since(m))
    run = {"a": run_a, "b": run_b, "c": run_c}[a.kind]
    results = await run(dev, port, a.soak)
    port.run = False
    with pathlib.Path(a.out).open("w", encoding="utf-8") as f:
        json.dump(
            {
                "name": a.name,
                "compiled": info.compilation_time,
                "esphome": info.esphome_version,
                "idle_rx_bytes_before": idle_junk,
                "api_lost": lost.is_set(),
                "results": results,
            },
            f,
            indent=1,
        )
    out = pathlib.Path(a.out)
    with out.with_name(f"{out.stem}-logs.txt").open("w", encoding="utf-8") as f:
        f.writelines(f"{t:.3f} {x}\n" for t, x in dev.logs)
    out.with_name(f"{out.stem}-p1out.bin").write_bytes(port.since(0))
    if lost.is_set():
        sys.exit("API connection lost during the run: results are incomplete")
    await cli.disconnect()


if __name__ == "__main__":
    asyncio.run(main())
