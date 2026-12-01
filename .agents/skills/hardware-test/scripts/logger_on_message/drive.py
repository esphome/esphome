"""drive.py HOST OUT: press the on_message test buttons, write OUT-events.txt with the obs lines received over the API."""

import asyncio
import pathlib
import sys
import time

from aioesphomeapi import ButtonInfo, LogLevel

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import pathlib

from apiconn import connect, log_text  # noqa: E402

HOST, OUT = sys.argv[1], sys.argv[2]
T0 = time.time()


async def main() -> None:
    c = await connect(HOST)
    info = await c.device_info()
    ents, _ = await c.list_entities_services()
    btns = {e.name: e.key for e in ents if isinstance(e, ButtonInfo)}
    ev = pathlib.Path(OUT + "-events.txt").open("w", encoding="utf-8")  # noqa: SIM115
    ev.write(f"# {info.name} {info.esphome_version} {info.compilation_time}\n")

    def on_log(m) -> None:
        t = log_text(m)
        if not ev.closed and ("[obs" in t or "BOOTDONE" in t):
            ev.write(f"{time.time() - T0:8.3f} LOG {t}\n")
            ev.flush()

    c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)

    def mark(s: str) -> None:
        ev.write(f"{time.time() - T0:8.3f} MARK {s}\n")
        ev.flush()
        print(f"{time.time() - T0:6.1f} {s}", flush=True)

    async def press(n: str, wait: float) -> None:
        mark(f"press {n}")
        c.button_command(btns[n])
        await asyncio.sleep(wait)

    await asyncio.sleep(1)
    await press("Clear", 1)
    await press("WarnMix", 1)
    await press("Report", 1)
    for n in ("ErrLiteral", "ErrStack", "ErrProgmem", "ErrTwice"):
        await press("Clear", 0.5)
        await press(n, 2.5)
        await press("Report", 1)
    await press("Clear", 1)
    await press("Burst", 4)
    await press("Report", 1)
    for _i in range(3):
        await press("Clear", 0.5)
        await press("Burst", 3)
        await press("Report", 1)
    mark("end")
    ev.close()
    await c.disconnect()


asyncio.run(main())
