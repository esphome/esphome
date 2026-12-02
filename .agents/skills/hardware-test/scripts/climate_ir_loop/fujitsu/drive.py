"""drive.py IP OUT.jsonl pr|base [FILTER]: run the steps and record the advertised steps, climate states and, unless
NOLOG is set, the API log lines. base drives the ARRAH2E entity only."""

import asyncio
import json
import os
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from aioesphomeapi import (
    ClimateFanMode,
    ClimateInfo,
    ClimateMode,
    ClimateSwingMode,
    LogLevel,
)
from apiconn import connect
import steps as S

MODES = {m.name.lower(): m for m in ClimateMode}
FANS = {m.name.lower(): m for m in ClimateFanMode}
SWINGS = {m.name.lower(): m for m in ClimateSwingMode}


async def main() -> None:
    ip, out, which = sys.argv[1:4]
    f = pathlib.Path(out).open("w", encoding="utf-8")  # noqa: SIM115

    def w(d: dict) -> None:
        f.write(json.dumps({"ts": time.time(), **d}) + "\n")
        f.flush()

    c = await connect(ip)
    ents, svcs = await c.list_entities_services()
    clim = {e.name: e for e in ents if isinstance(e, ClimateInfo)}
    for e in clim.values():
        w(
            {
                "type": "info",
                "name": e.name,
                "step": e.visual_target_temperature_step,
                "min": e.visual_min_temperature,
                "max": e.visual_max_temperature,
            }
        )
    byk = {e.key: e.name for e in clim.values()}
    st, cnt = {}, {}

    def on_state(s) -> None:
        if s.key in byk:
            st[byk[s.key]] = s
            cnt[byk[s.key]] = cnt.get(byk[s.key], 0) + 1

    c.subscribe_states(on_state)
    if not os.environ.get("NOLOG"):
        c.subscribe_logs(
            lambda m: w({"type": "log", "msg": m.message.decode(errors="replace")}),
            log_level=LogLevel.LOG_LEVEL_DEBUG,
        )
    inject = next(s for s in svcs if s.name == "inject")
    await asyncio.sleep(2)
    plan = S.tx_steps("A TX", "arrah2e")
    if which == "pr":
        plan += S.tx_steps("E TX", "arrew4e")
    plan += S.rx_steps()
    if len(sys.argv) > 4:
        plan = [
            p
            for p in plan
            if sys.argv[4] in p["tag"] or sys.argv[4] in p.get("ent", "")
        ]
    for i, p in enumerate(plan):
        w({"type": "step", "i": i, **p})
        before = cnt.get("A RX", 0)
        if p["kind"] == "inject":
            await c.execute_service(inject, {"frame": p["bytes"]})
        else:
            kw = {"mode": MODES[p["mode"]]}
            if p["mode"] != "off":
                kw.update(
                    target_temperature=float(p["t"]),
                    fan_mode=FANS[p["fan"]],
                    swing_mode=SWINGS[p["swing"]],
                )
            c.climate_command(clim[p["ent"]].key, **kw)
        # A RX decodes every frame on the air (also the other model's), so its state update ends the step; this keeps
        # steps apart when the ESP8266 API stalls for seconds
        t0 = time.monotonic()
        while cnt.get("A RX", 0) == before and time.monotonic() - t0 < 10:
            await asyncio.sleep(0.05)
        w(
            {
                "type": "rxwait",
                "i": i,
                "s": round(time.monotonic() - t0, 2),
                "timeout": cnt.get("A RX", 0) == before,
            }
        )
        await asyncio.sleep(float(os.environ.get("STEP_S", "1.2")))
        states = {
            n: {
                "mode": s.mode.name,
                "t": s.target_temperature,
                "fan": s.fan_mode.name,
                "swing": s.swing_mode.name,
            }
            for n, s in st.items()
        }
        w({"type": "states", "i": i, "states": states})
    w({"type": "done", "n": len(plan)})
    await c.disconnect()


asyncio.run(main())
