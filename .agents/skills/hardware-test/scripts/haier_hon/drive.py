"""drive.py HOST PORT OUTPREFIX SCENARIO [--first-alarm-unsolicited]

Runs the hOn simulator (hon_sim.HonSim) on PORT (the DUT's haier UART through its USB bridge) and drives the DUT over
the API. SCENARIO: presets (esphome#23021: presets in both control methods, airflow, external changes) or diag
(esphome#23024: hvac_action from Big Data, alarm entities, heap). Writes OUTPREFIX-sim.log (decoded frames),
OUTPREFIX-api.log (device logs and entity states) and OUTPREFIX-results.txt (one line per step).
"""

import asyncio
import pathlib
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent)]

from aioesphomeapi import (  # noqa: E402
    BinarySensorState,
    ClimateAction,
    ClimateMode,
    ClimatePreset,
    ClimateState,
    ClimateSwingMode,
    LogLevel,
    SelectState,
    TextSensorState,
)
from apiconn import connect, log_text, stop_event  # noqa: E402
from hon_sim import HonSim  # noqa: E402

HOST, PORT, OUT, SCEN = sys.argv[1:5]
if SCEN not in ("presets", "boot", "diag"):
    raise SystemExit(f"unknown scenario {SCEN}")
FLAGS = {"first-alarm-unsolicited", "reset", "no-hvac", "exact", "skip-alarms"}
FLAGS |= {"reset-case", "reset-bypass", "keep-alarms", "repeat-same"}
OPTS = ("boot-alarms", "hold", "alarm-gap", "late", "churn-gap", "churn-n")
opt = lambda a: "=" in a and a[2:].split("=", 1)[0] in OPTS  # noqa: E731
if bad := [a for a in sys.argv[5:] if a[2:] not in FLAGS and not opt(a)]:
    raise SystemExit(f"unknown options: {' '.join(bad)}")
RESET_SUB = ("--reset-bypass", "--keep-alarms", "--repeat-same", "--late=")
if (
    any(a.startswith(RESET_SUB) for a in sys.argv[5:])
    and "--reset-case" not in sys.argv
):
    raise SystemExit(
        "--reset-bypass, --keep-alarms, --repeat-same and --late= need --reset-case"
    )
if "--reset-case" in sys.argv and SCEN != "diag":
    raise SystemExit("--reset-case only runs in the diag scenario")
FIRST_UNSOLICITED = "--first-alarm-unsolicited" in sys.argv
sim = HonSim(PORT, f"{OUT}-sim.log")
apilog = pathlib.Path(f"{OUT}-api.log").open("a", encoding="utf-8", buffering=1)  # noqa: SIM115
res = pathlib.Path(f"{OUT}-results.txt").open("a", encoding="utf-8", buffering=1)  # noqa: SIM115
states: dict[str, object] = {}
raw: dict[str, str] = {}  # unquoted text and select values
keys: dict[str, int] = {}
names: dict[int, str] = {}
timeouts: list[str] = []  # failed waits; any of them fails the run


def arg(name: str, default: str) -> str:
    """Value of a --name=value option."""
    return next(
        (a.split("=", 1)[1] for a in sys.argv if a.startswith(f"--{name}=")), default
    )


def R(text: str) -> None:
    line = f"{sim.now():8.2f} {text}"
    print(line, flush=True)
    res.write(line + "\n")
    sim.log(f"STEP {text}")


def on_state(s) -> None:
    n = names.get(s.key, str(s.key))
    if isinstance(s, ClimateState):
        v = (
            f"mode={ClimateMode(s.mode).name} preset={ClimatePreset(s.preset).name} "
            f"action={ClimateAction(s.action).name} target={s.target_temperature} current={s.current_temperature}"
        )
    elif isinstance(s, (TextSensorState, SelectState)):
        raw[n] = s.state
        v = repr(s.state)
    elif isinstance(s, BinarySensorState):
        v = f"{s.state} missing={s.missing_state}"
    else:
        v = repr(getattr(s, "state", s))
    if states.get(n) != v:
        apilog.write(f"{sim.now():9.3f} STATE {n} = {v}\n")
    states[n] = v


def on_log(msg) -> None:
    apilog.write(f"{sim.now():9.3f} {log_text(msg)}\n")


def climate() -> str:
    return str(states.get("Haier AC"))


def frames_since(t: float) -> list[str]:
    out = []
    for _, k, info in sim.events_since(t, ("group", "single", "unknown_control")):
        if k == "group":
            out.append("GROUP[" + info + "]")
        elif k == "single":
            out.append(f"{info[0]}={info[1]}")
        else:
            out.append(f"?{info}")
    return out


async def wait_for(pred, timeout: float, label: str = "") -> bool:
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        await asyncio.sleep(0.1)
    if pred():
        return True
    if label:
        timeouts.append(label)
    R(f"WAIT TIMEOUT {label} after {timeout}s")  # visible in -results.txt
    return False


def ac_bits() -> str:
    return " ".join(
        f"{k}={sim.get_ctrl(k)}"
        for k in ("power", "ac_mode", "quiet", "fast", "sleep", "ten_degree", "vswing")
    )


async def main() -> None:
    sim.first_alarm_unsolicited = FIRST_UNSOLICITED
    sim.set_alarm_codes([int(x) for x in arg("boot-alarms", "").split(",") if x])
    sim.start()
    if "--reset" in sys.argv:
        sim.ser.rts = True
        await asyncio.sleep(0.2)
        sim.ser.rts = False
        R("DUT reset through EN")
    hs = await asyncio.to_thread(sim.wait_event, "version", 0, 90)
    R(f"handshake seen: {hs is not None}")
    if hs is None:
        timeouts.append("handshake")
    hs_t = hs[0] if hs else 0.0
    lost, on_stop = stop_event()
    cli = await connect(HOST, tries=90, on_stop=on_stop)
    ents, _ = await cli.list_entities_services()
    for e in ents:
        keys[e.name] = e.key
        names[e.key] = e.name
    climate_info = next(e for e in ents if e.name == "Haier AC")
    R(f"entities: {sorted(keys)}")
    R(
        f"supported presets: {[ClimatePreset(p).name for p in climate_info.supported_presets]} "
        f"supports_action={getattr(climate_info, 'supports_action', None)}"
    )
    cli.subscribe_states(on_state)
    cli.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)
    await wait_for(
        lambda: "target=nan" not in str(states.get("Haier AC", "target=nan")),
        60,
        "first status",
    )
    await asyncio.sleep(3)
    ckey = keys["Haier AC"]

    async def preset(p: ClimatePreset, label: str) -> None:
        t = sim.now()
        cli.climate_command(ckey, preset=p)
        await asyncio.sleep(4)
        R(
            f"{label} set {p.name}: frames={frames_since(t)} | AC: {ac_bits()} | reported: {climate()}"
        )

    async def press(name: str) -> None:
        cli.button_command(keys[name])
        await asyncio.sleep(0.5)

    # fmt: off
    if SCEN == "presets":
        for _ in range(5):
            cli.climate_command(ckey, mode=ClimateMode.COOL, target_temperature=24)
            if await wait_for(lambda: sim.get_ctrl("power") == 1, 6):
                break
        else:
            timeouts.append("power on")
        await asyncio.sleep(3)
        R(f"start: AC: {ac_bits()} | reported: {climate()}")
        order = [ClimatePreset.ECO, ClimatePreset.BOOST, ClimatePreset.SLEEP, ClimatePreset.ECO, ClimatePreset.NONE]
        for method in ("group", "single"):
            await press(f"Method {method}")
            for p in order:
                await preset(p, method)
            # ECO then OFF+NONE or FAN_ONLY+NONE, then back to COOL: quiet must stay off
            for away_mode in (ClimateMode.OFF, ClimateMode.FAN_ONLY):
                cli.climate_command(ckey, mode=ClimateMode.COOL, preset=ClimatePreset.ECO)
                await asyncio.sleep(5)
                R(f"{method} COOL+ECO: AC: {ac_bits()} | reported: {climate()}")
                t = sim.now()
                cli.climate_command(ckey, mode=away_mode, preset=ClimatePreset.NONE)
                await asyncio.sleep(5)
                R(f"{method} {away_mode.name}+NONE: frames={frames_since(t)} | AC: {ac_bits()} | reported: {climate()}")
                t = sim.now()
                cli.climate_command(ckey, mode=ClimateMode.COOL)
                await asyncio.sleep(5)
                R(f"{method} back to COOL after {away_mode.name}: frames={frames_since(t)} | AC: {ac_bits()} | "
                  f"reported: {climate()}")
                await asyncio.sleep(6)
                R(f"{method} 6 s later: AC: {ac_bits()} | reported: {climate()}")
            # airflow, with swing off so a fixed position is sent
            cli.climate_command(ckey, swing_mode=ClimateSwingMode.OFF)
            await asyncio.sleep(4)
            for btn in ("Action down", "Action max down", "Action down", "Lambda max down"):
                if btn not in keys:
                    R(f"{method} airflow {btn}: button not in this build")
                    continue
                t = sim.now()
                await press(btn)
                await asyncio.sleep(4)
                R(f"{method} airflow {btn}: frames={frames_since(t)} | AC vswing=0x{sim.get_ctrl('vswing'):X} | "
                  f"select={states.get('Vertical airflow')}")
            for opt in ("Center", "Max Down"):
                t = sim.now()
                cli.select_command(keys["Vertical airflow"], opt)
                await asyncio.sleep(4)
                R(f"{method} airflow select {opt}: frames={frames_since(t)} | AC vswing=0x{sim.get_ctrl('vswing'):X} | "
                  f"select={states.get('Vertical airflow')}")
            cli.climate_command(ckey, swing_mode=ClimateSwingMode.VERTICAL)
            await asyncio.sleep(4)
            R(f"{method} airflow swing back to VERTICAL: AC vswing=0x{sim.get_ctrl('vswing'):X}")
        # external changes, as from the IR remote
        await press("Method group")
        for label, bits in (("quiet", {"quiet": 1, "fast": 0, "sleep": 0}), ("fast", {"quiet": 0, "fast": 1, "sleep": 0}),
                            ("sleep", {"quiet": 0, "fast": 0, "sleep": 1}), ("quiet+sleep", {"quiet": 1, "fast": 0, "sleep": 1}),
                            ("none", {"quiet": 0, "fast": 0, "sleep": 0}), ("vswing UP", {"vswing": 0x04}),
                            ("vswing MAX_DOWN", {"vswing": 0x0A})):
            t = sim.now()
            sim.set_ctrl(**bits)
            await asyncio.sleep(15)
            R(f"external {label}: DUT control frames in 15 s={frames_since(t)} | AC: {ac_bits()} | reported: {climate()}"
              f" | select={states.get('Vertical airflow')}")
    elif SCEN == "boot":
        await asyncio.sleep(float(arg("hold", "5")))
        R(f"boot: alarm_active={states.get('Alarm active')} text={states.get('Active alarms')} | {climate()}")
    elif SCEN == "diag":
        await asyncio.sleep(3)
        R(f"boot: alarm_active={states.get('Alarm active')} text={states.get('Active alarms')} | {climate()}")
        cases = [
            ("COOL comp on", ClimateMode.COOL, {"compressor": 1, "defrost": 0}),
            ("COOL comp off", ClimateMode.COOL, {"compressor": 0, "defrost": 0}),
            ("COOL comp n/a", ClimateMode.COOL, {"compressor": 2, "defrost": 0}),
            ("HEAT comp on", ClimateMode.HEAT, {"compressor": 1, "defrost": 0}),
            ("HEAT defrost", ClimateMode.HEAT, {"compressor": 0, "defrost": 1}),
            ("HEAT comp off", ClimateMode.HEAT, {"compressor": 0, "defrost": 0}),
            ("DRY comp on", ClimateMode.DRY, {"compressor": 1, "defrost": 0}),
            ("DRY comp off", ClimateMode.DRY, {"compressor": 0, "defrost": 0}),
            ("FAN_ONLY", ClimateMode.FAN_ONLY, {"compressor": 0, "defrost": 0}),
            ("HEAT_COOL comp on, coil 12C < room 24C", ClimateMode.HEAT_COOL, {"compressor": 1, "defrost": 0, "indoor_coil": 64}),
            ("HEAT_COOL comp on, coil 40C > room 24C", ClimateMode.HEAT_COOL, {"compressor": 1, "defrost": 0, "indoor_coil": 120}),
            ("HEAT_COOL defrost", ClimateMode.HEAT_COOL, {"compressor": 0, "defrost": 1}),
            ("OFF", ClimateMode.OFF, {"compressor": 0, "defrost": 0}),
        ]
        for label, mode, big in ([] if "--no-hvac" in sys.argv else cases):
            sim.set_big(**big)
            cli.climate_command(ckey, mode=mode)
            t = sim.now() + 1.5
            await asyncio.sleep(1.5)
            # the reply to a control frame has no Big Data; wait for the next Big Data poll
            for _ in range(60):
                if await asyncio.to_thread(sim.wait_event, "bigdata_request", t, 0.5):
                    break
                await asyncio.sleep(0.5)
            else:
                R(f"hvac_action {label}: WAIT TIMEOUT for a Big Data poll")
                timeouts.append(f"Big Data poll {label}")
            await asyncio.sleep(1.5)
            R(f"hvac_action {label}: reported: {climate()}")
        # alarms, all unsolicited ALARM_STATUS frames like a real unit sends them
        for label, codes in (("one alarm 5", [5]), ("three alarms 5,12,40", [5, 12, 40]), ("cleared", []),
                             ("unknown codes 51,60,63", [51, 60, 63]), ("all 64 codes", list(range(64))),
                             ("cleared again", [])) + ((
                                 ("text 254 chars (4-9,50)", [4, 5, 6, 7, 8, 9, 50]),
                                 ("text 255 chars (13-21)", list(range(13, 22))),
                                 ("text 256 chars (4-9,48)", [4, 5, 6, 7, 8, 9, 48]),
                                 ("cleared third", [])) if "--exact" in sys.argv else ()):
            if "--skip-alarms" in sys.argv:
                break
            sim.set_alarm_codes(codes)
            sim.send_alarm_unsolicited(label)
            await asyncio.sleep(float(arg("alarm-gap", "3")))
            R(f"alarm {label}: alarm_active={states.get('Alarm active')} text={states.get('Active alarms')}")
        if "--reset-case" in sys.argv:
            for label, codes in (("alarm 5 before reset", [5]),):
                sim.set_alarm_codes(codes)
                sim.send_alarm_unsolicited(label)
                await asyncio.sleep(12)
                R(f"{label}: alarm_active={states.get('Alarm active')} text={states.get('Active alarms')}")
            sim.mute_all = True
            R("SIM stops answering (handshake loss)")
            t = sim.now()
            if "--reset-bypass" in sys.argv:
                await asyncio.sleep(48)
                sim.set_alarm_codes([7])
                sim.send_alarm_unsolicited("during handshake loss, just before the reset")
                await asyncio.sleep(1)
                R(f"alarm 7 during loss: text={raw.get('Active alarms')!r}")
            ok = await wait_for(lambda: "target=nan" in climate(), 120, "protocol reset")
            await asyncio.sleep(1)
            R(f"protocol reset seen={ok} after {sim.now() - t:.1f}s: alarm_active={states.get('Alarm active')} "
              f"text={raw.get('Active alarms')!r} | {climate()}")
            if "--keep-alarms" not in sys.argv:
                sim.set_alarm_codes([])
            sim.mute_all = False
            await wait_for(lambda: "target=nan" not in climate(), 60, "reconnect")
            await asyncio.sleep(4)
            if "--repeat-same" in sys.argv:
                for i in range(16):
                    sim.send_alarm_unsolicited(f"repeat {i}")
                    await asyncio.sleep(5)
                    R(f"repeat same alarm {i}: text={raw.get('Active alarms')!r}")
            R(f"after reconnect, no alarms: alarm_active={states.get('Alarm active')} text={raw.get('Active alarms')!r}")
            late = float(arg("late", "0"))
            if late:
                await asyncio.sleep(late)
            sim.set_alarm_codes([12])
            sim.send_alarm_unsolicited("after reconnect")
            await asyncio.sleep(12)
            R(f"alarm 12 after reconnect: alarm_active={states.get('Alarm active')} text={raw.get('Active alarms')!r}")
        # many updates for heap growth
        heap_lines_before = len(pathlib.Path(f"{OUT}-api.log").read_text(encoding="utf-8").splitlines())
        gap = float(arg("churn-gap", "1.2"))
        n = int(arg("churn-n", "200"))
        resets_before = sim.counts.get("version", 0)
        for i in range(n):
            sim.set_alarm_codes([i % 64, (i * 7) % 64] if i % 3 else [])
            sim.send_alarm_unsolicited(f"churn {i}")
            await asyncio.sleep(gap)
        sim.set_alarm_codes([])
        sim.send_alarm_unsolicited("final clear")
        await asyncio.sleep(12)
        churn_resets = sim.counts.get("version", 0) - resets_before
        R(f"alarm churn {n} x {gap}s, handshakes during churn={churn_resets}: alarm_active={states.get('Alarm active')} text={states.get('Active alarms')} "
          f"(heap lines start at api.log line {heap_lines_before})")
        if churn_resets:
            timeouts.append("protocol reset during churn")
    R(f"sim counts: {sim.counts}")
    # fmt: on
    if "Active alarms" in states:
        R(f"final text len={len(raw.get('Active alarms', ''))}")
    if lost.is_set():
        timeouts.append("API connection lost (DUT rebooted?)")
    if bad := {
        k: v
        for k, v in sim.counts.items()
        if k in ("bad_frame", "unknown", "unknown_control")
    }:
        R(f"WARN protocol anomalies from the DUT: {bad}, see -sim.log")
        # boot ROM noise can make a bad frame before the handshake, never after it
        if bad.keys() - {"bad_frame"} or sim.events_since(hs_t, ("bad_frame",)):
            timeouts.append(f"protocol anomalies {bad}")
    await cli.disconnect()
    alive = sim.th.is_alive()
    sim.stop()
    if not alive or "error" in sim.counts or timeouts:
        R(
            f"FAILED: simulator error or dead reader (alive={alive}) or timeouts {timeouts}, see -sim.log"
        )
        raise SystemExit(1)


asyncio.run(main())
