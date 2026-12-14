"""sssrc.py URL OUT [--codecs flac,pcm|pcm] [--seconds S] [--cycles N] [--gap S]

One-client Sendspin server (aiosendspin >= 11) that receives a client's source (microphone) stream.
Dials URL (no mDNS), trusts the client unpaired, asks the source role to start, records the decoded
PCM to OUT-<cycle>.wav and per-chunk wire stats to OUT-<cycle>-chunks.csv, then stops. --codecs sets
the source codecs listed in server/hello (order kept), so "pcm" makes a FLAC-preferring client fall back.
Prints START (announced codec/format/header), STATS lines every 5 s and an END summary per cycle.
"""

import argparse
import asyncio
import base64
import logging
import pathlib
import sys
import time
import wave

from aiosendspin.models.types import AudioCodec
from aiosendspin.noise.keys import Identity
from aiosendspin.noise.trust_store import InMemoryServerPairingStore
from aiosendspin.server import ClientConnectedEvent, SendspinServer
from aiosendspin.server.roles.source.events import (
    SourceStreamEndedEvent,
    SourceStreamStartedEvent,
)
from aiosendspin.server.roles.source.v1 import SourceV1Role

ap = argparse.ArgumentParser()
ap.add_argument("url")
ap.add_argument("out")
ap.add_argument("--codecs", default="flac,pcm")
ap.add_argument("--seconds", type=float, default=30)
ap.add_argument("--cycles", type=int, default=1)
ap.add_argument("--gap", type=float, default=3)
ap.add_argument("--port", type=int, default=8927)
ap.add_argument(
    "--approve",
    help="client id to approve for unpaired access before dialing (needed to win over another server)",
)
a = ap.parse_args()
CODECS = [AudioCodec(c) for c in a.codecs.split(",")]
SourceV1Role.accepted_codecs = staticmethod(lambda: list(CODECS))

st = {
    "raw": 0,
    "chunks": 0,
    "csv": None,
    "t0": None,
    "maxgap": 0.0,
    "last": None,
    "minlen": 1 << 30,
    "maxlen": 0,
}
_orig_start = SourceV1Role.on_client_stream_start


def on_start(self, payload):
    s = payload.source
    hdr = base64.b64decode(s.codec_header) if s.codec_header else b""
    info = ""
    if hdr[:4] == b"fLaC" and len(hdr) >= 42:
        si = hdr[8:42]
        info = (
            f" streaminfo min_block={int.from_bytes(si[0:2], 'big')} max_block={int.from_bytes(si[2:4], 'big')}"
            f" rate={int.from_bytes(si[10:13], 'big') >> 4} ch={((si[12] >> 1) & 7) + 1}"
            f" bps={(((si[12] & 1) << 4) | (si[13] >> 4)) + 1}"
        )
    print(
        f"START codec={s.codec.value} rate={s.sample_rate} ch={s.channels} bits={s.bit_depth} header_len={len(hdr)}{info}",
        flush=True,
    )
    return _orig_start(self, payload)


SourceV1Role.on_client_stream_start = on_start
_orig_chunk = SourceV1Role.on_binary_chunk


def on_chunk(self, mt, ts, data):
    now = time.monotonic()
    if st["t0"] is None:
        st["t0"] = now
    if st["last"] is not None:
        st["maxgap"] = max(st["maxgap"], now - st["last"])
    st["last"] = now
    st["raw"] += len(data)
    st["chunks"] += 1
    st["minlen"] = min(st["minlen"], len(data))
    st["maxlen"] = max(st["maxlen"], len(data))
    if st["csv"]:
        st["csv"].write(f"{now - st['t0']:.4f},{len(data)},{ts}\n")
    return _orig_chunk(self, mt, ts, data)


SourceV1Role.on_binary_chunk = on_chunk


async def main() -> None:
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
    connected = asyncio.Event()
    cid = {}

    def on_event(_srv, ev):
        if isinstance(ev, ClientConnectedEvent):
            cid["id"] = ev.client_id
            connected.set()
            print(f"EVENT connected {ev.client_id}", flush=True)
        else:
            print(f"EVENT {type(ev).__name__}", flush=True)

    server.add_event_listener(on_event)
    await server.start_server(port=a.port, discover_clients=False)

    async def approve(client_id):
        # aiosendspin 12: source@v1 requires pairing, so approve its family explicitly; 11: trust_unpaired.
        if hasattr(server, "approve_unpaired"):
            await server.approve_unpaired(client_id, approved_roles={"source"})
        else:
            await server.trust_unpaired(client_id)

    if a.approve:
        await approve(a.approve)
    server.connect_to_client(a.url, for_playback=True, retry_initial_connection=True)
    await asyncio.wait_for(connected.wait(), 60)
    if not a.approve:
        await approve(cid["id"])
    client = server.get_client(cid["id"])
    print(f"READY client={cid['id']} server_codecs={a.codecs}", flush=True)
    started: asyncio.Queue = asyncio.Queue()

    def on_client_event(_c, ev):
        if isinstance(ev, SourceStreamStartedEvent):
            started.put_nowait(ev)
        elif isinstance(ev, SourceStreamEndedEvent):
            print("EVENT source stream ended", flush=True)

    client.add_event_listener(on_client_event)
    failed = 0
    for cyc in range(a.cycles):
        for _ in range(100):
            role = client.role("source@v1")
            if role is not None:
                break
            await asyncio.sleep(0.2)
        if role is None:
            print(
                f"NO SOURCE ROLE negotiated={client.negotiated_role_ids} active={[r.role_id for r in client.active_roles]}",
                flush=True,
            )
            failed += 1
            break
        st.update(
            raw=0, chunks=0, t0=None, maxgap=0.0, last=None, minlen=1 << 30, maxlen=0
        )
        csv_path = pathlib.Path(f"{a.out}-{cyc}-chunks.csv")
        st["csv"] = csv_path.open("w", encoding="utf-8")  # noqa: SIM115
        while not started.empty():  # drop a late start from a NO STREAM cycle
            started.get_nowait()
        role.request_start()
        try:
            ev = await asyncio.wait_for(started.get(), 20)
        except TimeoutError:
            print(f"CYCLE {cyc} NO STREAM", flush=True)
            failed += 1
            role.request_stop()
            st["csv"].close()
            st["csv"] = None
            continue
        fmt = ev.audio_format
        w = wave.open(f"{a.out}-{cyc}.wav", "wb")  # noqa: SIM115
        w.setnchannels(fmt.channels)
        w.setsampwidth(fmt.bit_depth // 8)
        w.setframerate(fmt.sample_rate)
        pcm_bytes = 0
        t_end = time.monotonic() + a.seconds
        last_stat = time.monotonic()
        last_raw = 0
        it = ev.handle.__aiter__()
        while time.monotonic() < t_end:
            try:
                pcm, _ts = await asyncio.wait_for(
                    it.__anext__(), max(0.05, t_end - time.monotonic())
                )
            except TimeoutError:
                continue
            except StopAsyncIteration:
                left = t_end - time.monotonic()
                print(f"WARN cycle={cyc} stream ended {left:.1f} s early", flush=True)
                failed += 1
                break
            w.writeframes(pcm)
            pcm_bytes += len(pcm)
            if time.monotonic() - last_stat >= 5:
                dt = time.monotonic() - last_stat
                print(
                    f"STATS raw_Bps={(st['raw'] - last_raw) / dt:.0f} chunks={st['chunks']} pcm={pcm_bytes}",
                    flush=True,
                )
                last_stat = time.monotonic()
                last_raw = st["raw"]
        role.request_stop()
        await asyncio.sleep(1.0)
        w.close()
        st["csv"].close()
        st["csv"] = None
        dur = (st["last"] - st["t0"]) if st["t0"] else 0
        fb = fmt.channels * fmt.bit_depth // 8
        print(
            f"END cycle={cyc} chunks={st['chunks']} raw_bytes={st['raw']} pcm_bytes={pcm_bytes} "
            f"frames={pcm_bytes // fb} wire_s={dur:.2f} raw_Bps={st['raw'] / dur if dur else 0:.0f} "
            f"ratio={st['raw'] / pcm_bytes if pcm_bytes else 0:.3f} chunk_len={st['minlen']}..{st['maxlen']} "
            f"max_arrival_gap_ms={st['maxgap'] * 1000:.0f}",
            flush=True,
        )
        got = 100 * pcm_bytes // fb / (a.seconds * fmt.sample_rate)
        print(f"FRAMES cycle={cyc} got={got:.1f}% of {a.seconds:g} s", flush=True)
        # below 80 % fails below; judge partial loss by hand, the recipe lists 5-23 % on PCM
        if 80 <= got < 99:
            print(
                f"WARN cycle={cyc} partial loss: {100 - got:.1f}% of the frames missing",
                flush=True,
            )
        tail = t_end - st["last"] if st["last"] else a.seconds
        if got < 80 or tail > 2:
            print(
                f"WARN cycle={cyc} stream stalled (last chunk {tail:.1f} s before the end)",
                flush=True,
            )
            failed += 1
        await asyncio.sleep(a.gap)
    await server.close()
    return failed


if asyncio.run(main()):
    print("FAILED: a cycle did not stream for the full time", flush=True)
    sys.exit(1)
