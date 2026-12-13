"""Minimal Sendspin server (aiosendspin 11) that dials one client and streams PCM to it.

usage: ssserve.py URL [--play SECONDS] [--pcm FILE] [--bits 16|24] [--rate 48000]
       [--starve-every S --starve-ms M] [--chunk-ms 20] [--buffer-ms 2000]

Dials URL (ws://<device>:8928/sendspin) with discovery off, so other players on the network are left alone, and
trusts the client unpaired. With --play it streams stereo PCM for SECONDS: a raw s16le/s24le FILE (looped) or, with
no file, a generated 1000 Hz + 1500 Hz tone (the frequencies tonetrace.py looks for). Volume and mute come from the
device side (API), or from "vol N" / "mute 0|1" lines on stdin when stdin is a FIFO (server side, like Music
Assistant). --starve-every/--starve-ms pause the source so the device's buffers run dry.
"""

import argparse
import asyncio
import logging
import math
import os
from pathlib import Path
import stat
import sys
import time

from aiosendspin.noise.keys import Identity
from aiosendspin.noise.trust_store import InMemoryServerPairingStore
from aiosendspin.server import AudioFormat, ClientConnectedEvent, SendspinServer


def tone(seconds: float, rate: int, bits: int) -> bytes:
    out = bytearray()
    width = bits // 8
    full = (1 << (bits - 1)) - 1
    for i in range(int(rate * seconds)):
        s = 0.25 * math.sin(2 * math.pi * 1000 * i / rate) + 0.15 * math.sin(
            2 * math.pi * 1500 * i / rate
        )
        v = int(s * full).to_bytes(4, "little", signed=True)[:width]
        out += v + v
    return bytes(out)


async def stdin_commands(loop: asyncio.AbstractEventLoop, group) -> None:
    r = asyncio.StreamReader()
    await loop.connect_read_pipe(lambda: asyncio.StreamReaderProtocol(r), sys.stdin)
    while raw := await r.readline():
        if not (line := raw.decode().split()):
            continue
        pr = group.group_role("player")
        try:
            if pr is None:
                print(f"IGNORED {line}: no player role", flush=True)
            elif line[0] == "vol":
                print(
                    f"SRVVOL {line[1]} -> {pr.set_group_volume(int(line[1]))}",
                    flush=True,
                )
            elif line[0] == "mute" and hasattr(pr, "set_group_mute"):
                pr.set_group_mute(line[1] == "1")
            else:
                print(f"IGNORED {line}", flush=True)
        except (IndexError, ValueError) as e:
            print(f"BAD COMMAND {line}: {e!r}", flush=True)


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("url")
    ap.add_argument("--play", type=float, default=0)
    ap.add_argument("--pcm")
    ap.add_argument("--bits", type=int, default=16)
    ap.add_argument("--rate", type=int, default=48000)
    ap.add_argument("--starve-every", type=float, default=0)
    ap.add_argument("--starve-ms", type=int, default=0)
    ap.add_argument("--chunk-ms", type=int, default=20)
    ap.add_argument("--buffer-ms", type=int, default=2000)
    a = ap.parse_args()
    logging.basicConfig(
        level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s %(message)s"
    )
    loop = asyncio.get_running_loop()
    server = SendspinServer(
        loop,
        Identity.generate(),
        "bench-sendspin",
        pairing_store=InMemoryServerPairingStore(),
    )
    connected: asyncio.Future[str] = loop.create_future()

    def on_event(_srv, ev) -> None:
        print(f"EVENT {type(ev).__name__} {getattr(ev, 'client_id', '')}", flush=True)
        if isinstance(ev, ClientConnectedEvent) and not connected.done():
            connected.set_result(ev.client_id)

    server.add_event_listener(on_event)
    await server.start_server(port=8927, discover_clients=False)
    server.connect_to_client(a.url, retry_initial_connection=True)
    cid = await asyncio.wait_for(connected, 30)
    await server.trust_unpaired(cid)
    group = server.get_client(cid).group
    print(f"READY client={cid}", flush=True)
    if a.play <= 0:
        await asyncio.sleep(3)
        await server.close()
        return
    fmt = AudioFormat(sample_rate=a.rate, bit_depth=a.bits, channels=2)
    pcm = Path(a.pcm).read_bytes() if a.pcm else tone(10, a.rate, a.bits)
    step = a.rate * a.chunk_ms // 1000 * 2 * a.bits // 8
    # keep a reference so the task is not garbage collected
    background = (
        [asyncio.create_task(stdin_commands(loop, group))]
        if stat.S_ISFIFO(os.fstat(0).st_mode)
        else []
    )
    stream = group.start_stream()
    t_end = time.monotonic() + a.play
    next_starve = time.monotonic() + a.starve_every if a.starve_every else None
    pos = sent = errors = restarts = 0
    while time.monotonic() < t_end:
        chunk = pcm[pos : pos + step]
        pos += step
        if len(chunk) < step:
            pos = step
            chunk = pcm[:step]
        if next_starve and time.monotonic() >= next_starve:
            print(f"STARVE {time.time():.3f} {a.starve_ms} ms", flush=True)
            await asyncio.sleep(a.starve_ms / 1000)
            next_starve = time.monotonic() + a.starve_every
        if stream.is_stopped:
            print("STREAM STOPPED, restarting", flush=True)
            restarts += 1
            await asyncio.sleep(1)
            stream = group.start_stream()
        stream.prepare_audio(chunk, fmt)
        try:
            await stream.commit_audio()
        except Exception as e:  # noqa: BLE001
            print(f"COMMIT ERROR {e!r}", flush=True)
            errors += 1
            await asyncio.sleep(0.5)
            continue
        sent += 1
        if sent % (5000 // a.chunk_ms) == 0:
            print(f"SENT {sent * a.chunk_ms / 1000:.0f}s", flush=True)
        await stream.sleep_to_limit_buffer(a.buffer_ms * 1000)
    if hasattr(group, "stop_stream"):
        group.stop_stream()
    else:
        print(
            "WARNING: aiosendspin has no stop_stream; the stream ends with the server close",
            flush=True,
        )
    await asyncio.sleep(1)
    stdin_failed = False
    for task in background:
        if task.done() and not task.cancelled() and (e := task.exception()):
            print(f"STDIN TASK FAILED {e!r}", flush=True)
            stdin_failed = True
        task.cancel()
    await server.close()
    print(f"DONE sent={sent} commit_errors={errors} restarts={restarts}", flush=True)
    # failed commits, a mid-run restart, nothing sent or a dead command reader must not read as a clean run
    if errors or restarts or not sent or stdin_failed:
        sys.exit(1)


asyncio.run(main())
