"""drive.py HOST OUT MODE [SECONDS]: esphome#23285 trigger flows over the API.
MODE prime | main | soak. Every command is preceded by a `mark` STEP whose echo is awaited. OUT.json gets the soak
model counts and the REPORT lines.
"""

import asyncio
import json
import pathlib
import random
import sys
import time

from aioesphomeapi import (
    ButtonInfo,
    CoverInfo,
    EntityState,
    FanDirection,
    FanInfo,
    LightInfo,
    LogLevel,
)

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
from apiconn import connect, log_text  # noqa: E402

HOST, OUT, MODE = sys.argv[1], sys.argv[2], sys.argv[3]
SOAK_S = float(sys.argv[4]) if len(sys.argv) > 4 else 900
T0 = time.time()


async def main() -> None:
    c = await connect(HOST)
    ents, services = await c.list_entities_services()
    fan = next(e.key for e in ents if isinstance(e, FanInfo))
    lights = {e.name.lower(): e.key for e in ents if isinstance(e, LightInfo)}
    covers = {e.name.lower(): e.key for e in ents if isinstance(e, CoverInfo)}
    btns = {e.name: e.key for e in ents if isinstance(e, ButtonInfo)}
    mark_svc = next(s for s in services if s.name == "mark")
    S = asyncio.sleep
    seen: dict[str, asyncio.Event] = {}
    reports: list[str] = []
    rep_ev = asyncio.Event()
    states: dict[int, EntityState] = {}

    def on_log(m) -> None:
        t = log_text(m)
        if "STEP " in t:
            seen.setdefault(
                t.split("STEP ", 1)[1].rsplit(" t=", 1)[0].strip(), asyncio.Event()
            ).set()
        if "REPORT" in t:
            reports.append(t.split("REPORT", 1)[1].strip())
            if "mismatches" in t:
                rep_ev.set()

    def on_state(s) -> None:
        states[s.key] = s

    c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)
    c.subscribe_states(on_state)
    nstep = [0]

    async def step(s: str) -> None:
        nstep[0] += 1
        s = f"{nstep[0]} {s}"
        print(f"{time.time() - T0:7.1f} {s}", flush=True)
        ev = seen.setdefault(s, asyncio.Event())
        ev.clear()
        await c.execute_service(mark_svc, {"s": s})
        try:
            await asyncio.wait_for(ev.wait(), 15)
        except TimeoutError:
            raise SystemExit(f"no STEP echo for {s}") from None
        await S(0.15)

    def F(**kw) -> None:
        c.fan_command(fan, **kw)

    def L(name: str, **kw) -> None:
        c.light_command(lights[name], **kw)

    def press(n: str) -> None:
        c.button_command(btns[n])

    async def do(label: str, cmd, *a, wait: float = 1, **kw) -> None:
        await step(label)
        cmd(*a, **kw)
        await S(wait)

    async def blind_idle(target: float | None, tmo: float = 15) -> None:
        k = covers["blind"]
        end = time.time() + tmo
        while time.time() < end:
            s = states.get(k)
            if (
                s is not None
                and s.current_operation == 0
                and (target is None or abs(s.position - target) < 0.01)
            ):
                await S(0.4)
                return
            await S(0.05)
        raise SystemExit(f"TIMEOUT blind idle at {target}")

    async def blind_pos(p: float) -> None:
        await step(f"blind position {p}")
        c.cover_command(covers["blind"], position=p)
        await S(0.5)
        await blind_idle(p)

    async def report() -> str:
        rep_ev.clear()
        n0 = len(reports)
        press("Report")
        try:
            await asyncio.wait_for(rep_ev.wait(), 15)
        except TimeoutError:
            raise SystemExit("no REPORT") from None
        # a dropped counter line would pair a stale one with this mismatches line
        if len(reports) - n0 != 2 or "mismatches" in reports[-2]:
            raise SystemExit(f"REPORT lines lost: {reports[n0:]}")
        return reports[-2] + " | " + reports[-1]

    await S(1.5)
    if MODE == "prime":
        await do("prime fan off", F, state=False)
        await do(
            "prime fan on speed1 fwd osc0",
            F,
            state=True,
            speed_level=1,
            direction=FanDirection.FORWARD,
            oscillating=False,
        )
        await do("prime fan off", F, state=False)
        await do("prime mono off", L, "mono", state=False)
        await do("prime blind closed", press, "JumpClosed")
        await do("prime restart", press, "Restart")
    elif MODE == "main":
        # fan
        await do("fan on", F, state=True)
        await do("fan on again", F, state=True)
        await do("fan speed 2 (speedC chains speed 3)", F, speed_level=2, wait=1.5)
        await do("fan speed 3 again", F, speed_level=3)
        await do("fan speed 4", F, speed_level=4)
        await do("fan reverse", F, direction=FanDirection.REVERSE)
        await do("fan reverse again", F, direction=FanDirection.REVERSE)
        await do("fan osc off", F, oscillating=False)
        await do("fan osc on", F, oscillating=True)
        await do("fan osc on again", F, oscillating=True)
        await do("fan preset eco", F, preset_mode="eco")
        await do("fan preset eco again", F, preset_mode="eco")
        await do("fan preset boost", F, preset_mode="boost")
        await do("fan speed 1 clears preset", F, speed_level=1)
        await do("republish3 fan+blind", press, "Republish3")
        await do("fan off", F, state=False)
        await do("fan off again", F, state=False)
        await do(
            "fan on speed5 osc0 preset eco",
            F,
            state=True,
            speed_level=5,
            oscillating=False,
            preset_mode="eco",
        )
        await do(
            "fan forward osc on", F, direction=FanDirection.FORWARD, oscillating=True
        )
        await do("fan speed 2 while preset", F, speed_level=2, wait=1.5)
        await do("fan off", F, state=False)
        # lights
        await do("bin on", L, "bin", state=True)
        await do("bin on again", L, "bin", state=True)
        await do("bin off", L, "bin", state=False)
        await do("mono on 0.5", L, "mono", state=True, brightness=0.5)
        await do("mono on again 0.5", L, "mono", state=True, brightness=0.5)
        await do("mono 0.8", L, "mono", state=True, brightness=0.8)
        await do(
            "mono 0.3 t1s",
            L,
            "mono",
            state=True,
            brightness=0.3,
            transition_length=1.0,
            wait=2.5,
        )
        await do("mono off t2s", L, "mono", state=False, transition_length=2.0, wait=4)
        await do(
            "mono on 1.0 t2s",
            L,
            "mono",
            state=True,
            brightness=1.0,
            transition_length=2.0,
            wait=4,
        )
        await do(
            "mono off t2s then on at 0.7s",
            L,
            "mono",
            state=False,
            transition_length=2.0,
            wait=0.7,
        )
        L("mono", state=True, brightness=0.7)
        await S(3)
        await do("mono flash 1s", L, "mono", state=True, flash_length=1.0, wait=3)
        await do("mono off", L, "mono", state=False, wait=1.5)
        await do(
            "mono flash 1s from off", L, "mono", state=True, flash_length=1.0, wait=3
        )
        # cover
        await do("republish first publish", press, "RepublishFirst")
        await do("blind jump closed (already closed)", press, "JumpClosed")
        await blind_pos(1.0)
        await blind_pos(0.0)
        await step("blind open then stop mid")
        c.cover_command(covers["blind"], position=1.0)
        k = covers["blind"]
        end = time.time() + 10
        while time.time() < end:
            s = states.get(k)
            if s is not None and s.current_operation == 1 and 0.2 < s.position < 0.8:
                break
            await S(0.02)
        else:
            raise SystemExit("TIMEOUT blind never seen mid travel")
        c.cover_command(k, stop=True)
        await S(0.5)
        await blind_idle(None)
        if not 0.0 < (p := states[k].position) < 1.0:
            raise SystemExit(f"blind stop ignored, idle at {p}")
        await blind_pos(0.7)
        await blind_pos(0.3)
        await do("republish3 fan+blind", press, "Republish3")
        await blind_pos(1.0)
        await blind_pos(0.0)
        # end state and restore boot
        await do(
            "mono on 0.6 then restart", L, "mono", state=True, brightness=0.6, wait=1.5
        )
        await step("report")
        print(rep := await report(), flush=True)
        await do("restart", press, "Restart")
        # pairs 4 and 5 (speedA/speedB) run above the raw count by design, see the recipe
        pairs = rep.split(" | ")[0].split()
        if odd := [
            i
            for i, x in enumerate(pairs)
            if i not in (4, 5) and len(set(x.split("/"))) > 1
        ]:
            raise SystemExit(f"trigger and raw counts differ at pairs {odd}")
        cnt, raw = map(int, pairs[4].split("/"))
        if pairs[4] != pairs[5] or cnt <= raw:
            raise SystemExit(f"speedA/speedB counts wrong: {pairs[4]} {pairs[5]}")
    elif MODE == "soak":
        rnd = random.Random(23285)
        model = {
            "fan": [False, 0, 0],
            "mono": [False, 0, 0],
            "bin": [False, 0, 0],
            "blind": [0.0, 0, 0],
        }
        # [state, on_count, off_count]; blind: [pos, opened, closed]
        await step("soak start")
        r0 = await report()
        print("R0", r0, flush=True)
        if (st := states.get(covers["blind"])) is None:
            raise SystemExit("no blind state")
        model["blind"][0] = st.position
        # Seed on/off from the restored states so a light restored on does not skew the counts
        for name, key in (
            ("fan", fan),
            ("mono", lights["mono"]),
            ("bin", lights["bin"]),
        ):
            if (st := states.get(key)) is None:
                raise SystemExit(f"no {name} state")
            model[name][0] = st.state
        end = time.time() + SOAK_S
        nxt_rep = time.time() + 60
        n = 0
        while time.time() < end:
            n += 1
            k = rnd.choice(
                ["fan", "fan", "fanattr", "fanattr", "mono", "mono", "bin", "blind"]
            )
            if k == "fan":
                on = not model["fan"][0]
                await step(f"soak fan {'on' if on else 'off'}")
                F(state=on)
                model["fan"][0] = on
                model["fan"][1 if on else 2] += 1
                await S(0.3)
            elif k == "fanattr":
                a = rnd.choice(["speed", "dir", "osc", "preset"])
                if a == "speed":
                    v = rnd.choice([1, 3, 4, 5])
                    await step(f"soak fan speed {v}")
                    F(speed_level=v)
                elif a == "dir":
                    v = rnd.choice([FanDirection.FORWARD, FanDirection.REVERSE])
                    await step(f"soak fan dir {int(v)}")
                    F(direction=v)
                elif a == "osc":
                    v = rnd.choice([True, False])
                    await step(f"soak fan osc {int(v)}")
                    F(oscillating=v)
                else:
                    v = rnd.choice(["eco", "boost"])
                    await step(f"soak fan preset {v}")
                    F(preset_mode=v)
                await S(0.3)
            elif k in ("mono", "bin"):
                if k == "mono" and model["mono"][0] and rnd.random() < 0.4:
                    b = rnd.choice([0.2, 0.4, 0.6, 0.8, 1.0])
                    await do(
                        f"soak mono b {b}",
                        L,
                        "mono",
                        state=True,
                        brightness=b,
                        wait=0.3,
                    )
                    continue
                on = not model[k][0]
                tr = rnd.choice([0.0, 0.0, 0.5]) if k == "mono" else 0.0
                await step(f"soak {k} {'on' if on else 'off'} t{tr}")
                if k == "mono":
                    L(k, state=on, transition_length=tr)
                else:
                    L(k, state=on)
                model[k][0] = on
                model[k][1 if on else 2] += 1
                await S(0.3 + tr + 0.3)
            else:
                p = rnd.choice([0.0, 0.5, 1.0])
                if abs(p - model["blind"][0]) < 0.01:
                    continue
                await blind_pos(p)
                model["blind"][0] = p
                if p == 1.0:
                    model["blind"][1] += 1
                elif p == 0.0:
                    model["blind"][2] += 1
            if time.time() > nxt_rep:
                nxt_rep += 60
                r = await report()
                print(f"{time.time() - T0:7.1f} R {r}", flush=True)
        await S(2)
        await step("soak end")
        r1 = await report()
        print("R1", r1, flush=True)
        pathlib.Path(OUT + ".json").write_text(
            json.dumps(
                {"steps": n, "model": model, "r0": r0, "r1": r1, "reports": reports}
            ),
            encoding="utf-8",
        )
    await S(1)
    await c.disconnect()


asyncio.run(main())
