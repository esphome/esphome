"""Drive the simulated current_based blind over the API.
drv.py HOST LOGFILE STEP...  steps:
  open | close            full travel (position 1.0 / 0.0), wait for idle
  openfor:S | closefor:S  start, stop after S seconds
  openrev:S               open, after S seconds command close (reverse), wait for idle
  pos:X                   set position X (0..1), wait for idle
  num:NAME=VAL            set a template number by object id (sim_open_ms, sim_close_ms, sim_mode, sim_set_position)
  wait:S | restart | show
"""

import asyncio
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import pathlib

from aioesphomeapi import CoverOperation, LogLevel  # noqa: E402
from apiconn import connect, log_text  # noqa: E402

HOST, LOGF = sys.argv[1], sys.argv[2]
logf = pathlib.Path(LOGF).open("a", encoding="utf-8", buffering=1)  # noqa: SIM115
T0 = time.monotonic()
st: dict[str, object] = {}
keys: dict[str, int] = {}
names: dict[int, str] = {}


def out(s: str) -> None:
    line = f"{time.strftime('%H:%M:%S')} {s}"
    print(line, flush=True)
    logf.write(f"#DRV {line}\n")


async def setup():
    cli = await connect(HOST, tries=90)
    ents, _ = await cli.list_entities_services()
    for e in ents:
        keys[e.object_id] = e.key
        names[e.key] = e.object_id

    def on_state(s):
        n = names.get(s.key)
        if n:
            st[n] = s

    cli.subscribe_states(on_state)
    cli.subscribe_logs(
        lambda m: logf.write(f"{time.strftime('%H:%M:%S')} {log_text(m)}\n"),
        log_level=LogLevel.LOG_LEVEL_DEBUG,
    )
    await asyncio.sleep(1.5)
    return cli


def val(n):
    s = st.get(n)
    return None if s is None else getattr(s, "state", None)


def show(tag=""):
    c = st.get("blind")
    pos = None if c is None else round(c.position, 3)
    op = None if c is None else c.current_operation.name
    out(
        f"{tag} cover pos={pos} op={op} sim={val('sim_position')} "
        f"open_dur={val('open_duration')} close_dur={val('close_duration')}"
    )


async def wait_idle(timeout=75):
    t = time.monotonic()
    # the state update for the start can lag; wait for it (a no-op command never leaves IDLE)
    while time.monotonic() - t < 5:
        c = st.get("blind")
        if c is not None and c.current_operation != CoverOperation.IDLE:
            break
        await asyncio.sleep(0.05)
    while time.monotonic() - t < timeout:
        c = st.get("blind")
        if c is not None and c.current_operation == CoverOperation.IDLE:
            return time.monotonic() - t
        await asyncio.sleep(0.1)
    return None


async def main():
    cli = await setup()
    k = keys["blind"]
    show("start")
    for step in sys.argv[3:]:
        name, _, arg = step.partition(":")
        out(f"STEP {step}")
        if name in ("open", "close"):
            cli.cover_command(k, position=1.0 if name == "open" else 0.0)
            d = await wait_idle()
            await asyncio.sleep(1.5)
            show(f"{name} done after {d and round(d, 1)}s:")
        elif name in ("openfor", "closefor"):
            cli.cover_command(k, position=1.0 if name == "openfor" else 0.0)
            await asyncio.sleep(float(arg))
            cli.cover_command(k, stop=True)
            await asyncio.sleep(1.5)
            show(f"{name} {arg}s stopped:")
        elif name == "openrev":
            cli.cover_command(k, position=1.0)
            await asyncio.sleep(float(arg))
            cli.cover_command(k, position=0.0)
            d = await wait_idle()
            await asyncio.sleep(1.5)
            show(f"openrev {arg}s then close, idle after {d and round(d, 1)}s:")
        elif name == "pos":
            cli.cover_command(k, position=float(arg))
            d = await wait_idle()
            await asyncio.sleep(1.5)
            show(f"pos {arg} done after {d and round(d, 1)}s:")
        elif name == "num":
            n, _, v = arg.partition("=")
            cli.number_command(keys[n], float(v))
            await asyncio.sleep(0.5)
        elif name == "wait":
            await asyncio.sleep(float(arg))
        elif name == "show":
            show("show")
        elif name == "restart":
            cli.button_command(keys["restart"])
            await asyncio.sleep(3)
            await cli.disconnect()
            st.clear()
            await asyncio.sleep(5)
            cli = await setup()
            k = keys["blind"]
            show("after restart")
    await cli.disconnect()


asyncio.run(main())
