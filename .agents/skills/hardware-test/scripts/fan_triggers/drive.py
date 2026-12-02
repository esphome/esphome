"""drive.py HOST OUT [prime|bench]: fan change trigger sequence over the API; OUT-events.txt gets MARK and log lines."""

import asyncio
import pathlib
import sys
import time
from typing import Any

from aioesphomeapi import APIClient, ButtonInfo, FanDirection, FanInfo, LogLevel

HOST, OUT = sys.argv[1], sys.argv[2]
MODE = sys.argv[3] if len(sys.argv) > 3 else ""
T0 = time.time()


def st() -> float:
    return time.time() - T0


async def main() -> None:
    c = APIClient(HOST, 6053, None)
    await c.connect(login=True)
    info = await c.device_info()
    ents, _ = await c.list_entities_services()
    fan = next(e for e in ents if isinstance(e, FanInfo) and e.name == "Fan").key
    btns = {e.name: e for e in ents if isinstance(e, ButtonInfo)}
    ev = pathlib.Path(OUT + "-events.txt").open("w", encoding="utf-8")  # noqa: SIM115
    ev.write(f"# {info.name} {info.esphome_version} {info.compilation_time}\n")

    def on_log(m: Any) -> None:
        if ev.closed:
            return
        t = m.message.decode(errors="replace")
        if "FTRIG" in t or "CHAIN" in t or "BENCH" in t or "BOOTDONE" in t:
            ev.write(f"{st():8.3f} LOG {t}\n")

    c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)

    def mark(s: str) -> None:
        ev.write(f"{st():8.3f} MARK {s}\n")
        ev.flush()
        print(f"{st():6.1f} {s}", flush=True)

    S = asyncio.sleep

    async def cmd(desc: str, **kw: Any) -> None:
        mark(desc)
        c.fan_command(fan, **kw)
        await S(1.5)

    def press(n: str) -> None:
        mark(f"press {n}")
        c.button_command(btns[n].key)

    await S(2)
    if MODE == "prime":
        await cmd("prime off first", state=False)
        await cmd(
            "prime on speed1 fwd osc0",
            state=True,
            speed_level=1,
            direction=FanDirection.FORWARD,
            oscillating=False,
        )
        await cmd("prime off", state=False)
    elif MODE == "bench":
        press("Bench")
        await S(30)
    else:
        await cmd("on", state=True)
        await cmd("on again", state=True)
        await cmd("speed 2", speed_level=2)
        await cmd("speed 3 again", speed_level=3)
        await cmd("speed 4", speed_level=4)
        await cmd("reverse", direction=FanDirection.REVERSE)
        await cmd("reverse again", direction=FanDirection.REVERSE)
        await cmd("osc off", oscillating=False)
        await cmd("osc off again", oscillating=False)
        await cmd("preset eco", preset_mode="eco")
        await cmd("preset eco again", preset_mode="eco")
        await cmd("preset boost", preset_mode="boost")
        await cmd("speed 1 clears preset", speed_level=1)
        press("Republish3")
        await S(1.5)
        await cmd("off", state=False)
        await cmd("off again", state=False)
        await cmd(
            "on speed 5 osc on preset eco",
            state=True,
            speed_level=5,
            oscillating=True,
            preset_mode="eco",
        )
        await cmd("forward osc off", direction=FanDirection.FORWARD, oscillating=False)
        # the combined call above drops the preset, so set it alone
        await cmd("preset eco alone", preset_mode="eco")
        await cmd("speed 2 while preset", speed_level=2)
        await cmd("preset boost on", preset_mode="boost")
    await S(3)
    mark("end")
    ev.close()
    await c.disconnect()


asyncio.run(main())
