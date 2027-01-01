"""drive.py IP OUT.jsonl PLAN [FILTER]: run steps.plan(PLAN), mark each step on the device log and record the RX
climate states and the YI Warning binary sensor after it. FILTER keeps the steps whose tag contains it."""

import asyncio
import json
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from aioesphomeapi import (
    BinarySensorInfo,
    ClimateFanMode,
    ClimateInfo,
    ClimateMode,
    ClimatePreset,
    ClimateSwingMode,
    SwitchInfo,
)
from apiconn import connect
import steps as S

MODES = {m.name.lower(): m for m in ClimateMode}
FANS = {m.name.lower(): m for m in ClimateFanMode}
SWINGS = {m.name.lower(): m for m in ClimateSwingMode}
PRESETS = {m.name.lower(): m for m in ClimatePreset}


async def main() -> None:
    ip, out, which = sys.argv[1:4]
    plan = S.plan(which)
    if len(sys.argv) > 4:
        plan = [p for p in plan if sys.argv[4] in p["tag"]]
    f = pathlib.Path(out).open("w", encoding="utf-8")  # noqa: SIM115

    def w(d: dict) -> None:
        f.write(json.dumps({"ts": time.time(), **d}) + "\n")
        f.flush()

    c = await connect(ip)
    ents, svcs = await c.list_entities_services()
    clim = {e.name: e for e in ents if isinstance(e, ClimateInfo)}
    sws = {e.name: e for e in ents if isinstance(e, SwitchInfo)}
    svc = {s.name: s for s in svcs}
    byk = {e.key: e.name for e in clim.values()}
    bsk = {e.key: e.name for e in ents if isinstance(e, BinarySensorInfo)}
    st, cnt, warn = {}, {}, {}

    def on_state(s) -> None:
        if s.key in bsk:
            warn[bsk[s.key]] = s.state
            w({"type": "bs", "name": bsk[s.key], "state": s.state})
        elif s.key in byk:
            st[byk[s.key]] = s
            cnt[byk[s.key]] = cnt.get(byk[s.key], 0) + 1

    c.subscribe_states(on_state)
    await asyncio.sleep(2)
    rx = [n for n in clim if n.endswith("RX")]
    for i, p in enumerate(plan):
        await c.execute_service(svc["mark"], {"i": i})
        await asyncio.sleep(0.15)
        w({"type": "step", "i": i, **{k: v for k, v in p.items() if k != "raw"}})
        before = dict(cnt)
        k = p["kind"]
        if k == "inject":
            await c.execute_service(svc["inject_raw"], {"t": p["raw"]})
        elif k == "climate":
            kw = {"mode": MODES[p["mode"]]}
            if p["mode"] != "off":
                kw.update(
                    target_temperature=float(p["t"]),
                    fan_mode=FANS[p["fan"]],
                    swing_mode=SWINGS[p["swing"]],
                )
                if p.get("preset"):
                    kw["preset"] = PRESETS[p["preset"]]
            c.climate_command(clim[p["ent"]].key, **kw)
        elif k == "switch":
            c.switch_command(sws[p["sw"]].key, p["on"])
        elif k == "room":
            if p["t"] is None:
                await c.execute_service(svc["room_nan"], {})
            else:
                await c.execute_service(svc["set_room"], {"t": p["t"]})
        elif k == "wait":
            await asyncio.sleep(p["s"])
        wt = p.get("wait")
        t0 = time.monotonic()
        if wt in ("y", "any"):
            # "y" waits for Y RX; any RX climate decodes legacy frames of the other models too
            keys = ["Y RX"] if (wt == "y" and "Y RX" in clim) else rx
            lim = 4 if p.get("expect") == "reject" else 8
            while (
                all(cnt.get(n, 0) == before.get(n, 0) for n in keys)
                and time.monotonic() - t0 < lim
            ):
                await asyncio.sleep(0.05)
            await asyncio.sleep(0.8)
        elif wt == "t":
            await asyncio.sleep(3.0)
        else:
            await asyncio.sleep(0.5)
        changed = sorted(n for n in rx if cnt.get(n, 0) != before.get(n, 0))
        w(
            {
                "type": "states",
                "i": i,
                "changed": changed,
                "warn": dict(warn),
                "s": round(time.monotonic() - t0, 2),
                "states": {
                    n: {
                        "mode": s.mode.name,
                        "t": s.target_temperature,
                        "fan": s.fan_mode.name,
                        "swing": s.swing_mode.name,
                        "preset": s.preset.name,
                    }
                    for n, s in st.items()
                    if n in rx
                },
            }
        )
    w({"type": "done", "steps": len(plan)})
    await asyncio.sleep(1)
    await c.disconnect()
    f.close()


asyncio.run(main())
