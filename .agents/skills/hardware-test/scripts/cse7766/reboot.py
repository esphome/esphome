"""reboot.py IP COUNT OUTFILE: press the Restart button COUNT times; after each boot reconnect, subscribe to logs
and keep the cse7766 frame counter lines (frames since boot, cse7766 WARN lines since boot, warn flag) for 45 s.
Exits 1 when a boot gives no counter line or parses no frame, the link drops during the 45 s or the uptime shows
the device did not restart. API_KEY selects Noise."""

import asyncio
import contextlib
import pathlib
import re
import sys
import time

from aioesphomeapi import ButtonInfo, LogLevel

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from apiconn import connect, log_text, stop_event  # noqa: E402

IP, N, OUT = sys.argv[1], int(sys.argv[2]), sys.argv[3]


async def press_restart() -> float:
    """Returns the press time; a slow disconnect after it must not count against the uptime check."""
    # a lossy Wi-Fi link can time out the entity listing; retry it
    for _ in range(10):
        c = await connect(IP, tries=120)
        try:
            ents, _ = await c.list_entities_services()
            key = next(
                (
                    e.key
                    for e in ents
                    if isinstance(e, ButtonInfo) and e.name == "Restart"
                ),
                None,
            )
            if key is None:
                sys.exit("no button named Restart (add a `platform: restart` button)")
            pressed = time.monotonic()
            c.button_command(key)
            await asyncio.sleep(1)
            return pressed
        except Exception as e:  # noqa: BLE001
            print(f"press failed, retrying: {type(e).__name__}", flush=True)
        finally:
            with contextlib.suppress(Exception):
                await asyncio.wait_for(c.disconnect(), 5)
    sys.exit("could not press Restart")


async def reconnect():
    """Connect and read the device info, retrying the pair as press_restart() does."""
    for _ in range(5):
        lost, on_stop = stop_event()
        c = await connect(IP, tries=120, on_stop=on_stop)
        try:
            return c, lost, await c.device_info()
        except Exception as e:  # noqa: BLE001
            print(f"device_info failed, retrying: {type(e).__name__}", flush=True)
            with contextlib.suppress(Exception):
                await asyncio.wait_for(c.disconnect(), 5)
    sys.exit("could not read the device info after the restart")


async def main() -> None:
    with pathlib.Path(OUT).open("w", encoding="utf-8") as out:
        for i in range(N):
            pressed = await press_restart()
            await asyncio.sleep(8)
            t0 = time.monotonic()
            c, lost, di = await reconnect()
            back = time.monotonic() - t0
            got: list[tuple[float, str]] = []
            c.subscribe_logs(
                lambda m, got=got: got.append((time.monotonic(), log_text(m))),
                log_level=LogLevel.LOG_LEVEL_VERBOSE,
            )
            with contextlib.suppress(TimeoutError):
                await asyncio.wait_for(lost.wait(), 45)
            dropped = lost.is_set()
            with contextlib.suppress(Exception):
                await asyncio.wait_for(c.disconnect(), 5)
            lines = [x for _, x in got]
            cnt = [x for x in lines if "frames parsed" in x]
            w = [x for x in lines if ("[W]" in x or "[E]" in x) and "cse7766" in x]
            # write the boot's lines before the checks below can exit
            out.write(
                f"== boot {i + 1} reconnect after {back:.1f} s, compiled {di.compilation_time}\n"
            )
            out.writelines(x + "\n" for x in cnt + w)
            if dropped:
                out.write("API link lost before the 45 s ended\n")
            out.flush()
            if dropped:
                sys.exit(f"boot {i + 1}: API link lost during the 45 s capture")
            if not cnt:
                sys.exit(f"boot {i + 1}: no counter line in 45 s")
            if not any(int(re.search(r"frames parsed: (\d+)", x)[1]) for x in cnt):
                sys.exit(f"boot {i + 1}: no frame parsed in 45 s")
            # uptime at the first counter line, against the time since the press when it arrived (+1 s rounding)
            seen = next(t for t, x in got if "frames parsed" in x)
            if int(re.search(r"up=(\d+)s", cnt[0])[1]) > seen - pressed + 1:
                sys.exit(f"boot {i + 1}: device did not restart ({cnt[0]})")
            print(
                f"boot {i + 1}:",
                *(re.sub(r".*frames parsed: ", "", x) for x in cnt),
                f"cse7766 W/E after connect {len(w)}",
                sep="\n  ",
                flush=True,
            )


asyncio.run(main())
