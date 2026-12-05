"""Camera driver: camdrv.py HOST single N OUTDIR | stream SECONDS OUTDIR [renew_s]

single: request N single images, one at a time, save each JPEG.
stream: keep a stream open (re-request every renew_s), count frames, log heap sensors and TRIG lines,
save every 100th frame; after the run, stop renewing and wait 8 s for stream_stop. Exits 1 when no frame arrived,
the stream stalled for more than 10 s, frames still arrived 6 to 8 s after the stop, the API stopped answering
after the stop, or a frame lacks JPEG markers.
"""

import asyncio
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from aioesphomeapi import CameraInfo, CameraState, LogLevel, SensorInfo, SensorState  # noqa: E402
from apiconn import connect, log_text  # noqa: E402


async def main() -> None:
    host, mode = sys.argv[1], sys.argv[2]
    c = await connect(host)
    ents, _ = await c.list_entities_services()
    cam = next(e for e in ents if isinstance(e, CameraInfo))
    sens = {e.key: e.name for e in ents if isinstance(e, SensorInfo)}
    frames: list[tuple[float, int]] = []
    newest: list[bytes] = []
    got = asyncio.Event()
    bad = [0]  # frames without the JPEG start and end markers
    t0 = time.monotonic()

    def on_state(s) -> None:
        if isinstance(s, CameraState) and s.key == cam.key:
            bad[0] += s.data[:2] != b"\xff\xd8" or s.data[-2:] != b"\xff\xd9"
            frames.append((time.monotonic() - t0, len(s.data)))
            if len(frames) == 1:
                print(f"{frames[0][0]:7.1f} FIRST frame", flush=True)
            newest[:] = [s.data]
            got.set()
        elif isinstance(s, SensorState) and s.key in sens:
            print(
                f"{time.monotonic() - t0:7.1f} SENS {sens[s.key]}={s.state:.0f}",
                flush=True,
            )

    def on_log(m) -> None:
        t = log_text(m)
        if "TRIG" in t or "mipi_csi" in t or "[E]" in t or "[W]" in t:
            print(f"{time.monotonic() - t0:7.1f} LOG {t}", flush=True)

    c.subscribe_states(on_state)
    c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)
    await asyncio.sleep(1)

    if mode == "single":
        n, out = int(sys.argv[3]), sys.argv[4]
        pathlib.Path(out).mkdir(exist_ok=True, parents=True)
        for i in range(n):
            got.clear()
            t = time.monotonic()
            c.request_single_image()
            await asyncio.wait_for(got.wait(), 15)
            path = f"{out}/single{i}.jpg"
            with pathlib.Path(path).open("wb") as f:
                f.write(newest[0])
            print(
                f"SINGLE {i} {len(newest[0])} B in {time.monotonic() - t:.2f}s -> {path}",
                flush=True,
            )
            await asyncio.sleep(1)
    else:
        secs, out = float(sys.argv[3]), sys.argv[4]
        renew = float(sys.argv[5]) if len(sys.argv) > 5 else 2.0
        pathlib.Path(out).mkdir(exist_ok=True, parents=True)
        start = time.monotonic()
        saved = 0
        last_report = start
        while time.monotonic() - start < secs:
            c.request_image_stream()
            await asyncio.sleep(renew)
            if len(frames) // 100 > saved and newest:
                saved = len(frames) // 100
                with pathlib.Path(f"{out}/stream{saved:03d}.jpg").open("wb") as f:
                    f.write(newest[0])
            if time.monotonic() - last_report >= 30:
                last_report = time.monotonic()
                el = last_report - start
                print(
                    f"{last_report - t0:7.1f} STAT frames={len(frames)} fps={len(frames) / el:.2f}",
                    flush=True,
                )
        el = time.monotonic() - start
        n = len(frames)
        sizes = [s for _, s in frames]
        if newest:
            with pathlib.Path(f"{out}/stream_last.jpg").open("wb") as f:
                f.write(newest[0])
        with pathlib.Path(f"{out}/frames.txt").open("w", encoding="utf-8") as f:
            f.writelines(f"{t:.3f} {n}\n" for t, n in frames)
        times = [start - t0] + [t for t, _ in frames] + [time.monotonic() - t0]
        gaps = [b - a for a, b in zip(times, times[1:], strict=False)]
        print(
            f"RESULT frames={n} secs={el:.1f} fps={n / el:.2f} "
            f"size_min={min(sizes, default=0)} size_max={max(sizes, default=0)} "
            f"max_gap={max(gaps, default=0):.2f}s",
            flush=True,
        )
        print("waiting for stream stop (no renew)", flush=True)
        await asyncio.sleep(6)
        n6 = len(frames)
        await asyncio.sleep(2)
        print(f"after stop: frames={len(frames)} (was {n})", flush=True)
        try:  # a lost connection also stops the frames; prove the board still answers
            await asyncio.wait_for(c.device_info(), 10)
        except Exception as err:  # noqa: BLE001
            sys.exit(f"API lost during the stream stop wait: {err!r}")
        if n == 0 or max(gaps) > 10 or len(frames) > n6:
            await c.disconnect()
            sys.exit(
                "no frames"
                if n == 0
                else "stream stalled"
                if max(gaps) > 10
                else "stream did not stop"
            )
    await c.disconnect()
    if bad[0]:
        sys.exit(f"{bad[0]} frames without JPEG start and end markers")


asyncio.run(main())
