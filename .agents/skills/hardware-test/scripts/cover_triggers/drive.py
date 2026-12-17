"""drive.py HOST OUT [prime|bench|reenter]: cover trigger sequence over the API; writes OUT-events.txt."""

import asyncio
from collections.abc import Callable
import pathlib
import sys
import time
from typing import Any

from aioesphomeapi import (
    APIClient,
    ButtonInfo,
    CoverInfo,
    CoverState,
    LogLevel,
    SwitchInfo,
)

HOST, OUT = sys.argv[1], sys.argv[2]
MODE = sys.argv[3] if len(sys.argv) > 3 else ""
REENTER = MODE == "reenter"
T0 = time.time()


def st() -> float:
    return time.time() - T0


async def main() -> None:
    c = APIClient(HOST, 6053, None)
    await c.connect(login=True)
    info = await c.device_info()
    ents, _ = await c.list_entities_services()
    covers = {e.name: e for e in ents if isinstance(e, CoverInfo)}
    btns = {e.name: e for e in ents if isinstance(e, ButtonInfo)}
    sws = {e.name: e for e in ents if isinstance(e, SwitchInfo)}
    A, B = covers["Blind"].key, covers["Shade"].key
    ev = pathlib.Path(OUT + "-events.txt").open("w", encoding="utf-8")  # noqa: SIM115
    ev.write(f"# {info.name} {info.esphome_version} {info.compilation_time}\n")
    state = {}

    def on_state(s: Any) -> None:
        if isinstance(s, CoverState):
            state[s.key] = s

    c.subscribe_states(on_state)

    def on_log(m: Any) -> None:
        t = m.message.decode(errors="replace")
        if ev.closed:
            return
        if (
            "TRIG" in t
            or "KICK" in t
            or "REENTER" in t
            or "BOOTDONE" in t
            or "REPUBLISH" in t
            or "BENCH" in t
        ):
            ev.write(f"{st():8.3f} LOG {t}\n")

    c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)

    def mark(s: str) -> None:
        ev.write(f"{st():8.3f} MARK {s}\n")
        ev.flush()
        print(f"{st():6.1f} {s}", flush=True)

    S = asyncio.sleep

    async def until(
        pred: Callable[[CoverState], bool], what: str, tmo: float = 12.0
    ) -> None:
        end = time.time() + tmo
        while time.time() < end:
            s = state.get(A)
            if s is not None and pred(s):
                return
            await S(0.02)
        mark(f"TIMEOUT waiting for {what}")
        raise TimeoutError(what)

    target = [None]

    async def idle() -> None:
        t = target[0]
        await until(
            lambda s: (
                s.current_operation == 0 and (t is None or abs(s.position - t) < 0.01)
            ),
            f"idle at {t}",
        )
        await S(0.5)

    def pos(p: float) -> None:
        target[0] = p
        mark(f"A position {p}")
        c.cover_command(A, position=p)

    def press(n: str) -> None:
        mark(f"press {n}")
        c.button_command(btns[n].key)

    await S(2)
    if MODE == "prime":
        press("JumpClosed")
        await S(1)
        mark("B position 0.0")
        c.cover_command(B, position=0.0)
        await S(2)
        mark("end")
        ev.close()
        await c.disconnect()
        return
    if MODE == "bench":
        press("Bench")
        await S(25)
        await S(2)
        mark("end")
        ev.close()
        await c.disconnect()
        return
    if REENTER:
        press("JumpClosed")
        await S(1)
        mark("Reenter on")
        c.switch_command(sws["Reenter"].key, True)
        await S(1)
        pos(1.0)
        await idle()
        await S(2)
        await S(3)
        mark("end")
        ev.close()
        await c.disconnect()
        return
    press("RepublishFirst")
    await S(1)
    press("JumpClosed")
    await S(1)
    pos(1.0)
    await idle()
    pos(0.0)
    await idle()
    pos(1.0)
    await until(
        lambda s: s.current_operation == 1 and 0.15 < s.position < 0.85, "opening mid"
    )
    mark("A stop")
    c.cover_command(A, stop=True)
    target[0] = None
    await idle()
    pos(0.7)
    await idle()
    pos(0.2)
    await idle()
    mark("A tilt 0.3")
    c.cover_command(A, tilt=0.3)
    await S(1)
    mark("A tilt 0.8")
    c.cover_command(A, tilt=0.8)
    await S(1)
    press("Republish3")
    await S(1)
    press("RepublishTilt")
    await S(1)
    press("RepublishTilt")
    await S(1)
    pos(0.5)
    await idle()
    mark("rapid open stop close")
    c.cover_command(A, position=1.0)
    c.cover_command(A, stop=True)
    c.cover_command(A, position=0.0)
    await until(lambda s: s.current_operation == 2 and s.position < 0.45, "closing mid")
    mark("A stop")
    c.cover_command(A, stop=True)
    target[0] = None
    await idle()
    press("JumpOpen")
    await S(1)
    press("JumpClosed")
    await S(1)
    press("JumpOpen")
    await S(1)
    pos(0.5)
    await idle()
    press("OpenWhileMoving")
    await S(1)
    for p in (1.0, 0.0, 1.0, 1.0, 0.0):
        mark(f"B position {p}")
        c.cover_command(B, position=p)
        await S(1)
    pos(0.0)
    await idle()
    await S(3)
    mark("end")
    ev.close()
    await c.disconnect()


asyncio.run(main())
