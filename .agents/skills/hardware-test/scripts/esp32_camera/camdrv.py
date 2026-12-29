"""Camera driver: camdrv.py HOST OUTPREFIX STEPS...
Steps: q=N (quality), fs=N (frame size index), br=N, ct=N, hog=MB (PSRAM hog), pwr=on|off (camera rail), wait=S,
stream=S (stream for S seconds, collect frames), single (single image request), dump, pins, readdr, save=NAME (save
next frame), fscycle=N:IDX,IDX,... (N rounds while streaming), fssingle=N:IDX,... (each change during a pending
single image request). A number step fails when its camtest log line is missing or shows the value did not
take; stream and single fail when the frame size differs from the last fs= step. single and save first wait for an
earlier stream to expire."""

import asyncio
import contextlib
import hashlib
import json
import pathlib
import re
import struct
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from aioesphomeapi import ButtonInfo, CameraState, NumberInfo, SwitchInfo  # noqa: E402
from apiconn import connect, log_text  # noqa: E402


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
    want = [None]  # dims of the last fs= step
    last_stream = [0.0]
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

    camlog = []

    def on_log(m):
        txt = log_text(m)
        append(logf, f"{time.strftime('%H:%M:%S')} {txt}\n")
        if "camtest" in txt:
            camlog.append(txt)

    cli.subscribe_logs(on_log, log_level=5)
    cli.subscribe_states(on_state)
    res = pathlib.Path(out + "-res.jsonl")

    def num(name, v):
        cli.number_command(keys[name], float(v))

    def req_stream():
        last_stream[0] = time.monotonic()
        cli.request_image_stream()

    async def stream_expired():
        # the API stops a stream 5 s after the last request; stream frames must not pass a single request
        await asyncio.sleep(max(0.0, last_stream[0] + 6 - time.monotonic()))

    async def num_checked(name, v):
        # the set_action logs one camtest line; fail when it is missing or shows the value did not take
        n0 = len(camlog)
        num(name, v)
        line = None
        t = time.monotonic()
        while line is None and time.monotonic() - t < 3:
            await asyncio.sleep(0.05)
            line = next((s for s in camlog[n0:] if NUM_LOG[name] in s), None)
        ok = line is not None and "returned false" not in line
        if ok and name == "psram_hog_mb":
            ok = float(v) == 0 or " held," in line
        if ok and name in ("quality", "brightness", "contrast"):
            got = re.search(r"now (-?\d+)", line)
            ok = got is not None and int(got.group(1)) == int(float(v))
        if not ok:
            print(
                f"NUMBER {name}={v} FAILED: {line or 'no camtest log line in 3 s'}",
                flush=True,
            )
        return ok

    async def stream_for(sec, label):
        start = len(frames)
        t0 = time.monotonic()
        while time.monotonic() - t0 < sec:
            req_stream()
            await asyncio.sleep(1.0)
        fr = frames[start:]
        times = [t0] + [f[0] for f in fr] + [time.monotonic()]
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
            "last_dims_ok": want[0] is None or (bool(fr) and fr[-1][2] == want[0]),
            "max_gap": round(
                max(b - a for a, b in zip(times, times[1:], strict=False)), 2
            ),
        }
        print(json.dumps(r), flush=True)
        append(res, json.dumps(r) + "\n")
        return r

    async def wait_dims(want, t_set, timeout=15):
        # first complete frame with the wanted width x height after t_set
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            for f in frames:
                if f[0] > t_set and f[2] == want and f[3]:
                    return f[0] - t_set
            req_stream()
            frame_evt.clear()
            with contextlib.suppress(TimeoutError):
                await asyncio.wait_for(frame_evt.wait(), 0.5)
        return None

    # Indexes are the driver's framesize_t values, which ESP32CameraFrameSize uses.
    W = {
        0: (96, 96),
        1: (160, 120),
        2: (128, 128),
        3: (176, 144),
        4: (240, 176),
        5: (240, 240),
        6: (320, 240),
        7: (320, 320),
        8: (400, 296),
        9: (480, 320),
        10: (640, 480),
        11: (800, 600),
        12: (1024, 768),
        13: (1280, 720),
        14: (1280, 1024),
        15: (1600, 1200),
        16: (1920, 1080),
        17: (720, 1280),
        18: (864, 1536),
        19: (2048, 1536),
        20: (2560, 1440),
        21: (2560, 1600),
        22: (1080, 1920),
        23: (2560, 1920),
        24: (2592, 1944),
    }
    numbers = {
        "q": "quality",
        "fs": "frame_size",
        "br": "brightness",
        "ct": "contrast",
        "hog": "psram_hog_mb",
    }
    NUM_LOG = {
        "quality": "set quality",
        "frame_size": "set frame size",
        "brightness": "set brightness",
        "contrast": "set contrast",
        "psram_hog_mb": "PSRAM hog",
    }
    buttons = {
        "pins": ("pins", 3),
        "readdr": ("readdress", 0.5),
        "dump": ("sensor_dump", 0.5),
    }
    fails = 0
    for st in steps:
        k, _, v = st.partition("=")
        if k in numbers:
            fails += not await num_checked(numbers[k], v)
            if k == "fs":
                want[0] = W.get(int(float(v)))
            await asyncio.sleep(0.5)
        elif k in buttons:
            cli.button_command(keys[buttons[k][0]])
            await asyncio.sleep(buttons[k][1])
        elif k == "wait":
            await asyncio.sleep(float(v))
        elif k == "pwr":
            cli.switch_command(swkey, {"off": True, "on": False}[v])
            await asyncio.sleep(0.3)
        elif k == "stream":
            r = await stream_for(float(v.split(":")[0]), v)
            fails += (
                r["n"] == 0
                or r["bad"] > 0
                or r["max_gap"] > 10
                or not r["last_dims_ok"]
            )
        elif k == "single":
            await stream_expired()
            n0 = len(frames)
            t = time.monotonic()
            cli.request_single_image()
            while len(frames) == n0 and time.monotonic() - t < 10:
                await asyncio.sleep(0.05)
            f = frames[-1] if len(frames) > n0 else None
            fails += f is None or not f[2] or not f[3] or want[0] not in (None, f[2])
            r = {
                "label": "single",
                "lat": (f[0] - t) if f else None,
                "len": f[1] if f else None,
                "dims": f[2] if f else None,
            }
            print(json.dumps(r), flush=True)
            append(res, json.dumps(r) + "\n")
        elif k == "save":
            await stream_expired()
            save_next[0] = v
            n0 = len(frames)
            cli.request_single_image()
            t = time.monotonic()
            while save_next[0] and time.monotonic() - t < 10:
                await asyncio.sleep(0.05)
            f = frames[-1] if len(frames) > n0 else None
            if save_next[0] or not f[2] or not f[3] or want[0] not in (None, f[2]):
                print(
                    f"SAVE {v} FAILED: no frame in 10 s or a bad one: {f}", flush=True
                )
                save_next[0] = None
                fails += 1
        elif k in ("fscycle", "fssingle"):
            rounds, _, idxs = v.partition(":")
            idxs = [int(x) for x in idxs.split(",")]
            if k == "fssingle":
                await stream_expired()
            for rnd in range(int(rounds)):
                for ix in idxs:
                    t_set = time.monotonic()
                    want[0] = W[ix]
                    if k == "fssingle":
                        # size change first, then a single image request that waits through the restart
                        n0 = len(frames)
                        num("frame_size", ix)
                        cli.request_single_image()
                        while len(frames) == n0 and time.monotonic() - t_set < 12:
                            await asyncio.sleep(0.02)
                        f = frames[n0] if len(frames) > n0 else None
                        fails += f is None or f[2] != W[ix] or not f[3]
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
                    req_stream()
                    num("frame_size", ix)
                    lat = await wait_dims(W[ix], t_set)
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
                        fails += 1
                    await asyncio.sleep(0.3)
        else:
            sys.exit(f"unknown step {st!r}")
    await asyncio.sleep(1)
    await cli.disconnect()
    if fails:
        sys.exit(f"{fails} failed steps")


asyncio.run(main())
