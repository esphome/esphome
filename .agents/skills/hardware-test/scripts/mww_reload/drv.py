"""drv.py HOST MODE [args]: press the mww test build's buttons; the wake words play on the BOX's own speaker.

MODES: press NAME... | play [PHRASE] | baseline N | cycles N GAP_MS (enable, then play at once and again 3 s later)
| silent N GAP_MS (cycles with no sound) | warm N GAP_MS [play] | switch N | startstop N
env PHRASE ("Okay Nabu", "Hey Jarvis" or anything else for the third WAV), SILENT_S (seconds per silent cycle).
"""

import asyncio
from collections.abc import Callable
import os
from pathlib import Path
import sys
import time

from aioesphomeapi import ButtonInfo, NumberInfo

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from apiconn import connect  # noqa: E402

WAV_BUTTON = {"Okay Nabu": "say_nabu", "Hey Jarvis": "say_jarvis"}


def ts() -> str:
    return time.strftime("%H:%M:%S") + f".{int(time.time() * 1000) % 1000:03d}"


async def main() -> None:
    host, mode, args = sys.argv[1], sys.argv[2], sys.argv[3:]
    cli = await connect(host)
    ents, _ = await cli.list_entities_services()
    btn = {e.object_id: e.key for e in ents if isinstance(e, ButtonInfo)}
    num = {e.object_id: e.key for e in ents if isinstance(e, NumberInfo)}

    def press(n: str) -> None:
        print(f"{ts()} PRESS {n}", flush=True)
        cli.button_command(btn[n])

    async def play(phrase: str = "") -> None:
        phrase = phrase or os.environ.get("PHRASE", "Okay Nabu")
        press(WAV_BUTTON.get(phrase, "say_other"))
        await asyncio.sleep(1.5)

    async def steps(*seq: str | float | Callable[[], None]) -> None:
        for s in seq:
            if isinstance(s, str):
                await play(s)
            elif callable(s):
                s()
            else:
                await asyncio.sleep(s)

    if mode == "press":
        for n in args:
            press(n)
            await asyncio.sleep(0.5)
    elif mode == "play":
        await play(" ".join(args))
    elif mode == "baseline":
        for i in range(int(args[0])):
            print(f"{ts()} BASELINE {i + 1}", flush=True)
            await play()
            await asyncio.sleep(3)
    elif mode in ("cycles", "silent"):
        n, gap = int(args[0]), int(args[1])
        cli.number_command(num["gap_ms"], gap)
        # the device plays "Okay Nabu" right after enable() and again 3 s later when play_after is 1
        cli.number_command(num["play_after"], 1 if mode == "cycles" else 0)
        wait = 6 if mode == "cycles" else float(os.environ.get("SILENT_S", "6"))
        await asyncio.sleep(0.5)
        for i in range(n):
            print(f"{ts()} CYCLE {i + 1} gap={gap}", flush=True)
            press("cycle_nabu")
            await asyncio.sleep(wait + gap / 1000)
    elif mode == "warm":
        n, gap = int(args[0]), int(args[1])
        cli.number_command(num["gap_ms"], gap)
        await asyncio.sleep(0.5)
        for i in range(n):
            print(f"{ts()} WARM {i + 1} gap={gap}", flush=True)
            press("warm_cycle")
            await asyncio.sleep(3)
            if "play" in args[2:]:
                await steps("Okay Nabu", 3)
    elif mode == "switch":
        for i in range(int(args[0])):
            print(f"{ts()} SWITCH {i + 1}", flush=True)
            press("disable_nabu")
            press("enable_jarvis")
            await steps(2, "Okay Nabu", 2, "Hey Jarvis", 2)
            press("disable_jarvis")
            press("enable_nabu")
            await steps(2, "Hey Jarvis", 2, "Okay Nabu", 2)
    elif mode == "startstop":
        for i in range(int(args[0])):
            print(f"{ts()} STARTSTOP {i + 1}", flush=True)
            await steps(
                lambda: press("mww_stop"),
                1,
                "Okay Nabu",
                1,
                lambda: press("mww_start"),
                2,
                "Okay Nabu",
                2,
            )
    else:
        sys.exit(f"unknown mode {mode}")
    press("peek")
    await asyncio.sleep(1)
    await cli.disconnect()


asyncio.run(main())
