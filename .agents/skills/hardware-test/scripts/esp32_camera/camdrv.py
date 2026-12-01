"""Camera driver: camdrv.py HOST OUTPREFIX STEPS...
Steps: q=N (quality), fs=N (frame size index), br=N, ct=N, wait=S, stream=S (stream for S seconds, collect frames),
single (single image request), dump, save=NAME (save next frame), fscycle=N:IDX,IDX,... (N rounds while streaming),
fssingle=N:IDX,... (each change during a pending single image request)."""

import asyncio
import contextlib
import hashlib
import json
import pathlib
import struct
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from aioesphomeapi import ButtonInfo, CameraState, NumberInfo, SwitchInfo  # noqa: E402
from apiconn import connect  # noqa: E402


def append(path, text):
    with path.open("a", encoding="utf-8") as f:
        f.write(text)


def jpeg_dims(d: bytes):
    if len(d) < 4 or d[0:2] != b"\xff\xd8":
        return None
    i = 2
    while i + 9 < len(d):
        if d[i] != 0xFF:
            return None
        m = d[i + 1]
        if m in (0xC0, 0xC1, 0xC2):
            h, w = struct.unpack(">HH", d[i + 5 : i + 9])
            return (w, h)
        ln = struct.unpack(">H", d[i + 2 : i + 4])[0]
        i += 2 + ln
    return None


async def main():
    host, out = sys.argv[1], sys.argv[2]
    steps = sys.argv[3:]
    frames = []  # (t, len, dims, valid_eoi)
    logf = pathlib.Path(out + "-dev.txt")
    save_next = [None]
    frame_evt = asyncio.Event()

    def on_state(s):
        if isinstance(s, CameraState):
            d = bytes(s.data)
            dims = jpeg_dims(d)
            eoi = d[-2:] == b"\xff\xd9"
            frames.append(
                (time.monotonic(), len(d), dims, eoi, hashlib.md5(d).hexdigest())
            )
            if save_next[0]:
                pathlib.Path(save_next[0]).write_bytes(d)
                save_next[0] = None
            frame_evt.set()

    cli = await connect(host)
    ents, _ = await cli.list_entities_services()
    keys = {e.object_id: e.key for e in ents if isinstance(e, (NumberInfo, ButtonInfo))}
    swkey = next(e.key for e in ents if isinstance(e, SwitchInfo))
    print("entities", sorted(keys), flush=True)

    def on_log(m):
        txt = (
            m.message.decode(errors="replace")
            if isinstance(m.message, bytes)
            else m.message
        )
        append(logf, f"{time.strftime('%H:%M:%S')} {txt}\n")

    cli.subscribe_logs(on_log, log_level=5)
    cli.subscribe_states(on_state)
    res = pathlib.Path(out + "-res.jsonl")

    def num(name, v):
        cli.number_command(keys[name], float(v))

    async def stream_for(sec, label):
        start = len(frames)
        t0 = time.monotonic()
        while time.monotonic() - t0 < sec:
            cli.request_image_stream()
            await asyncio.sleep(1.0)
        fr = frames[start:]
        sizes = [f[1] for f in fr]
        dims = sorted({f[2] for f in fr if f[2]})
        r = {
            "label": label,
            "n": len(fr),
            "avg": sum(sizes) / len(sizes) if sizes else 0,
            "min": min(sizes) if sizes else 0,
            "max": max(sizes) if sizes else 0,
            "dims": dims,
            "bad": sum(1 for f in fr if not f[3] or not f[2]),
            "fps": len(fr) / sec,
            "uniq": len({f[4] for f in fr}),
        }
        print(json.dumps(r), flush=True)
        append(res, json.dumps(r) + "\n")
        return r

    async def wait_dims(want, t_set, timeout=15, keep_stream=True):
        # first frame with the wanted width x height after t_set
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            for f in frames:
                if f[0] > t_set and f[2] == want:
                    return f[0] - t_set
            if keep_stream:
                cli.request_image_stream()
            frame_evt.clear()
            with contextlib.suppress(TimeoutError):
                await asyncio.wait_for(frame_evt.wait(), 0.5)
        return None

    W = {
        0: (160, 120),
        1: (176, 144),
        2: (240, 176),
        3: (320, 240),
        4: (400, 296),
        5: (640, 480),
        6: (800, 600),
        7: (1024, 768),
        8: (1280, 1024),
        9: (1600, 1200),
        10: (1920, 1080),
        11: (720, 1280),
        12: (864, 1536),
        13: (2048, 1536),
        14: (2560, 1440),
        15: (2560, 1600),
        16: (1080, 1920),
        17: (2560, 1920),
    }
    for st in steps:
        k, _, v = st.partition("=")
        if k == "q":
            num("quality", v)
            await asyncio.sleep(0.5)
        elif k == "fs":
            num("frame_size", v)
            await asyncio.sleep(0.5)
        elif k == "br":
            num("brightness", v)
            await asyncio.sleep(0.5)
        elif k == "ct":
            num("contrast", v)
            await asyncio.sleep(0.5)
        elif k == "wait":
            await asyncio.sleep(float(v))
        elif k == "pins":
            cli.button_command(keys["pins"])
            await asyncio.sleep(3)
        elif k == "hog":
            num("psram_hog_mb", v)
            await asyncio.sleep(0.5)
        elif k == "pwr":
            cli.switch_command(swkey, v == "off")
            await asyncio.sleep(0.3)
        elif k == "readdr":
            cli.button_command(keys["readdress"])
            await asyncio.sleep(0.5)
        elif k == "dump":
            cli.button_command(keys["sensor_dump"])
            await asyncio.sleep(0.5)
        elif k == "stream":
            await stream_for(float(v.split(":")[0]), v)
        elif k == "single":
            n0 = len(frames)
            t = time.monotonic()
            cli.request_single_image()
            while len(frames) == n0 and time.monotonic() - t < 10:
                await asyncio.sleep(0.05)
            f = frames[-1] if len(frames) > n0 else None
            r = {
                "label": "single",
                "lat": (f[0] - t) if f else None,
                "len": f[1] if f else None,
                "dims": f[2] if f else None,
            }
            print(json.dumps(r), flush=True)
            append(res, json.dumps(r) + "\n")
        elif k == "save":
            save_next[0] = v
            n0 = len(frames)
            cli.request_single_image()
            t = time.monotonic()
            while save_next[0] and time.monotonic() - t < 10:
                await asyncio.sleep(0.05)
        elif k in ("fscycle", "fssingle"):
            rounds, _, idxs = v.partition(":")
            idxs = [int(x) for x in idxs.split(",")]
            for rnd in range(int(rounds)):
                for ix in idxs:
                    t_set = time.monotonic()
                    if k == "fssingle":
                        # size change first, then a single image request that waits through the restart
                        n0 = len(frames)
                        num("frame_size", ix)
                        cli.request_single_image()
                        while len(frames) == n0 and time.monotonic() - t_set < 12:
                            await asyncio.sleep(0.02)
                        f = frames[n0] if len(frames) > n0 else None
                        r = {
                            "label": k,
                            "round": rnd,
                            "fs": ix,
                            "dims": W[ix],
                            "lat": (f[0] - t_set) if f else None,
                            "got": f[2] if f else None,
                            "len": f[1] if f else None,
                            "n": len(frames) - n0,
                        }
                        print(json.dumps(r), flush=True)
                        append(res, json.dumps(r) + "\n")
                        await asyncio.sleep(1.0)
                        continue
                    cli.request_image_stream()
                    num("frame_size", ix)
                    lat = await wait_dims(W[ix], t_set, keep_stream=(k == "fscycle"))
                    if lat is None and k == "fssingle":
                        cli.request_single_image()
                        lat = await wait_dims(W[ix], t_set, 10, keep_stream=False)
                    r = {
                        "label": k,
                        "round": rnd,
                        "fs": ix,
                        "dims": W[ix],
                        "lat": lat,
                        "len": frames[-1][1] if frames else None,
                    }
                    print(json.dumps(r), flush=True)
                    append(res, json.dumps(r) + "\n")
                    if lat is None:
                        print("STUCK", flush=True)
                    await asyncio.sleep(0.3)
    await asyncio.sleep(1)
    await cli.disconnect()


asyncio.run(main())
