"""nvsdrv.py HOST BURSTS [GAP_S] [MAX_LOST]: keep a camera stream open, press 'NVS burst' BURSTS times.

Per burst prints frames in the GAP_S seconds before and after, whether NVSBURST was logged, and whether the
connection dropped (device reset). Reconnects after a drop; stops after MAX_LOST drops.
"""

import asyncio
import contextlib
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from aioesphomeapi import ButtonInfo, CameraInfo, CameraState, LogLevel  # noqa: E402
from apiconn import connect, log_text  # noqa: E402


async def main() -> None:
    host, bursts = sys.argv[1], int(sys.argv[2])
    gap = float(sys.argv[3]) if len(sys.argv) > 3 else 6.0
    max_lost = int(sys.argv[4]) if len(sys.argv) > 4 else 5
    frames = [0]
    nvs_logs: list[str] = []
    lost = asyncio.Event()
    t0 = time.monotonic()
    ok = drops = stalls = unconfirmed = bad_writes = 0

    async def on_stop(expected: bool) -> None:
        lost.set()

    async def session():
        lost.clear()
        c = await connect(host, tries=120, on_stop=on_stop)
        ents, _ = await c.list_entities_services()
        cam = next(e for e in ents if isinstance(e, CameraInfo))
        btn = next(e for e in ents if isinstance(e, ButtonInfo) and "NVS" in e.name)

        def on_state(s) -> None:
            if isinstance(s, CameraState) and s.key == cam.key:
                frames[0] += 1

        def on_log(m) -> None:
            t = log_text(m)
            if "NVSBURST" in t:
                nvs_logs.append(t)

        c.subscribe_states(on_state)
        c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)

        async def renew() -> None:
            while not lost.is_set():
                c.request_image_stream()
                await asyncio.sleep(2)

        def renew_done(t: asyncio.Task) -> None:
            if not t.cancelled() and t.exception():
                print(f"renew task error: {t.exception()!r}", flush=True)
                lost.set()

        task = asyncio.create_task(renew())
        task.add_done_callback(renew_done)
        return c, btn, task

    c, btn, task = await session()
    await asyncio.sleep(gap)
    i = 0
    while i < bursts:
        f0 = frames[0]
        await asyncio.sleep(gap)
        before = frames[0] - f0
        n_logs = len(nvs_logs)
        try:
            c.button_command(btn.key)
        except Exception as e:  # noqa: BLE001
            print(f"button_command: {e!r}", flush=True)
            lost.set()
        f1 = frames[0]
        for _ in range(int(gap * 10)):
            if lost.is_set() or len(nvs_logs) > n_logs:
                break
            await asyncio.sleep(0.1)
        logged = len(nvs_logs) > n_logs
        if not logged:
            # no log line: the device hung; wait for the watchdog to drop the connection
            with contextlib.suppress(TimeoutError):
                await asyncio.wait_for(lost.wait(), 40)
        else:
            await asyncio.sleep(gap)
        after = frames[0] - f1
        el = time.monotonic() - t0
        i += 1
        if lost.is_set():
            drops += 1
            print(
                f"{el:7.1f} BURST {i} DROP frames_before={before} frames_after={after} logged={logged}",
                flush=True,
            )
            task.cancel()
            with contextlib.suppress(Exception):
                await c.disconnect()
            if drops >= max_lost:
                break
            await asyncio.sleep(3)
            c, btn, task = await session()
            await asyncio.sleep(gap)
        elif before == 0 or after == 0:
            # no frames on one side: the stream did not run or did not survive the writes
            stalls += 1
            print(
                f"{el:7.1f} BURST {i} STALL frames_before={before} frames_after={after}",
                flush=True,
            )
        elif logged and " failed=0" not in nvs_logs[-1]:
            bad_writes += 1
            print(f"{el:7.1f} BURST {i} WRITE FAILED {nvs_logs[-1]}", flush=True)
        else:
            ok += 1
            # the API log line is sometimes lost; count it, the serial NVSBURST count is the reference
            unconfirmed += not logged
            print(
                f"{el:7.1f} BURST {i} OK frames_before={before} frames_after={after} logged={logged} "
                f"{nvs_logs[-1] if logged else ''}",
                flush=True,
            )
    print(
        f"RESULT bursts={i} ok={ok} unconfirmed={unconfirmed} stalls={stalls} drops={drops} "
        f"bad_writes={bad_writes} frames_total={frames[0]}",
        flush=True,
    )
    task.cancel()
    await c.disconnect()
    # no burst confirmed by its log line means the button or the log stream did nothing
    if drops or stalls or bad_writes or not ok or unconfirmed == ok:
        sys.exit(1)


asyncio.run(main())
