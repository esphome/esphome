"""Stand in for Home Assistant's voice pipeline over the native API (no real pipeline).

usage: fakeha.py HOST TTSBASE CASE [REPEAT]
  env API_KEY (Noise key), RUN_END_DELAY, CHAIN_SCRIPT, RESTART_DELAY, EXPECT_DROP, TTS_LOG (ttssrv.py's log, default
  srv.log next to this script). TTSBASE like http://<host>:8766 (ttssrv.py).
CASE:
  nevermind   start, STT, intent, RUN_END without TTS (device: AWAITING_RESPONSE -> IDLE)
  full        start, streaming TTS (intent-progress, tts_start_streaming=1) served at once, TTS_END, RUN_END
  fullend     start, non-streaming TTS (TTS_END url) served at once, RUN_END
  chain       idle_restarts=2, start once, answer every start with the CHAIN_SCRIPT script (default nevermind)
  cut         idle_restarts=3, press va_start_cut (device shuts the API send side), then reconnect and read counts
  cont        start_continuous, answer 5 runs with the nevermind script, then stop
  stopstream  streaming TTS URL held 30 s by the server, press va_stop 2 s after intent-progress, start again
  stopend     non-streaming TTS_END URL held 30 s, press va_stop 2 s after TTS_END, start again
  late        streaming TTS URL held 3 s then served, press va_stop 1 s after intent-progress (late fetch check)
  stophdr     like stopstream, but the server sends the headers at once and holds the body; latehdr likewise for late
  stopearly   press va_stop 50 ms after the start request, before RUN_START
  stoptts     fullend with va_stop 0.7 s after TTS_END
  disc        start, then drop the connection 0.5 s after STT_START, reconnect
  contdisc    start_continuous, drop the connection after STT_END (mic stopped, awaiting the response), reconnect
  contdiscmic start_continuous, drop the connection 0.5 s after STT_START, reconnect
RUN_END_DELAY is the gap between TTS_END and RUN_END, RESTART_DELAY the gap between a stop and the next start
(default 4 s: a stop during a header fetch blocks the device loop 3 to 3.6 s, and a start pressed in that time is
dropped; set 1 with EXPECT_DROP=1 to probe that: the restart is then pressed on time without waiting for the
stop signal, and a dropped or honoured restart is reported, not failed).
Prints a wall clock timeline; device timings come from the serial capture. Exits 1 on an unknown case, a repeat
without a start request (except cut), a full, fullend or stoptts repeat (or a chain run with CHAIN_SCRIPT full or
fullend and RUN_END_DELAY under the device's 2 s fallback) whose TTS URL ttssrv.py never served, a cont or chain run
short of its starts, a cont that sent start requests after its stop, a stopearly without a stop request, a
stop-and-restart case (stopstream, stopend, late, stophdr, latehdr) without a request for its held URL, without its
second start request (unless EXPECT_DROP) or (streaming ones) without the device's stop signal within 5 s, a cut that
left the connection up or let a start request through, or a pipeline script that raised or was still running at the
end (neither counted in cut, where the device closes the connection under it).
"""

import asyncio
import contextlib
import itertools
import os
from pathlib import Path
import sys
import time

from aioesphomeapi import VoiceAssistantEventType as E

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import apiconn  # noqa: E402

HOST, BASE, CASE = sys.argv[1], sys.argv[2], sys.argv[3]
REPEAT = int(sys.argv[4]) if len(sys.argv) > 4 else 1
T0 = time.time()
RUN_END_DELAY = float(os.environ.get("RUN_END_DELAY", "0"))
RESTART_DELAY = float(os.environ.get("RESTART_DELAY", "4.0"))
TTS_LOG = Path(os.environ.get("TTS_LOG", Path(__file__).resolve().parent / "srv.log"))
CHAIN_SCRIPT = os.environ.get("CHAIN_SCRIPT", "nevermind")
EXPECT_DROP = os.environ.get("EXPECT_DROP") == "1"
STREAMING = ("stopstream", "late", "full", "stophdr", "latehdr")


def tts_log_size() -> int:
    try:
        return TTS_LOG.stat().st_size
    except OSError:
        return 0


def tts_served(since: int, name: str, word: str = "SENT") -> bool:
    """True when ttssrv.py logged WORD (SENT: served, REQ: requested) for NAME after byte offset SINCE of its log."""
    try:
        with TTS_LOG.open("rb") as f:
            f.seek(since)
            text = f.read().decode(errors="replace")
    except OSError:
        return False
    return any(f" {word} " in x and f"/{name}" in x for x in text.splitlines())


def mark(s: str) -> None:
    print(f"{time.time():.3f} +{time.time() - T0:7.3f} {s}", flush=True)


class Ctx:
    cli = None
    relay_port = 0
    hold_eof = False
    keys: dict = {}
    starts: list = []
    stops: list = []
    ann_finished: list = []
    audio_bytes = 0
    script = "nevermind"
    tag = ""
    run_n = 0
    pipeline_tasks: list = []
    stop_seen = None
    lost = None
    no_stop = 0


C = Ctx()


def ev(t, data=None):
    C.cli.send_voice_assistant_event(t, data)
    mark(f"sent {t.name.replace('VOICE_ASSISTANT_', '')} {data or ''}")


async def pipeline(n: int, script: str) -> None:
    url = None
    if script in STREAMING:
        hold = {
            "stopstream": "hold/30",
            "late": "hold/3",
            "full": "ok",
            "stophdr": "hdr/30",
            "latehdr": "hdr/3",
        }[script]
        url = f"{BASE}/{hold}/{C.tag}-r{n}.flac"
    elif script in ("stopend", "fullend"):
        url = f"{BASE}/{'hold/30' if script == 'stopend' else 'ok'}/{C.tag}-r{n}.flac"
    if script == "stopearly":
        await asyncio.sleep(0.05)
        mark("PRESS va_stop (before RUN_START)")
        C.cli.button_command(C.keys["va_stop"])
        return
    if script == "stoptts":
        url = f"{BASE}/ok/{C.tag}-r{n}.flac"
    await asyncio.sleep(0.2)
    ev(E.VOICE_ASSISTANT_RUN_START, {"url": url} if script in STREAMING else None)
    ev(E.VOICE_ASSISTANT_STT_START)
    if script in ("disc", "contdiscmic"):
        await asyncio.sleep(0.5)
        mark("DISCONNECT mid-run")
        await C.cli.disconnect(force=True)
        return
    await asyncio.sleep(1.0)
    ev(E.VOICE_ASSISTANT_STT_END, {"text": "test command"})
    ev(E.VOICE_ASSISTANT_INTENT_START)
    if script == "contdisc":
        await asyncio.sleep(0.5)
        mark("DISCONNECT after STT_END (mic stopped, awaiting response)")
        await C.cli.disconnect(force=True)
        return
    if script in STREAMING:
        await asyncio.sleep(0.2)
        ev(E.VOICE_ASSISTANT_INTENT_PROGRESS, {"tts_start_streaming": "1"})
        if script in ("stopstream", "late", "stophdr", "latehdr"):
            await asyncio.sleep(1.0 if script.startswith("late") else 2.0)
            C.stop_seen = asyncio.Event()
            mark("PRESS va_stop")
            pressed = time.monotonic()
            C.cli.button_command(C.keys["va_stop"])

            async def restart() -> None:
                # the restart gap is timed from the stop press, not from the wait for the stop signal
                await asyncio.sleep(
                    max(0.0, RESTART_DELAY - (time.monotonic() - pressed))
                )
                mark("PRESS va_start (start right after the stop)")
                C.script = "nevermind"
                C.cli.button_command(C.keys["va_start"])

            if EXPECT_DROP:
                C.pipeline_tasks.append(
                    asyncio.get_running_loop().create_task(restart())
                )
            # the stop signal goes out after the media player stop, which can block the loop 3.0 to 3.6 s
            try:
                await asyncio.wait_for(C.stop_seen.wait(), 5)
                mark("device signalled stop; ending the run like HA")
            except TimeoutError:
                mark("no stop signal from device within 5 s")
                C.no_stop += 1
            ev(E.VOICE_ASSISTANT_RUN_END)
            if not EXPECT_DROP:
                await restart()
            return
        await asyncio.sleep(0.3)
    ev(
        E.VOICE_ASSISTANT_INTENT_END,
        {"conversation_id": "c1", "continue_conversation": "0"},
    )
    if script == "nevermind":
        ev(E.VOICE_ASSISTANT_RUN_END)
        return
    ev(E.VOICE_ASSISTANT_TTS_START, {"text": "okay"})
    ev(E.VOICE_ASSISTANT_TTS_END, {"url": url})
    if script == "stoptts":

        async def stopper():
            await asyncio.sleep(0.7)
            mark("PRESS va_stop (during TTS)")
            C.cli.button_command(C.keys["va_stop"])

        C.pipeline_tasks.append(asyncio.get_running_loop().create_task(stopper()))
    if RUN_END_DELAY:
        await asyncio.sleep(RUN_END_DELAY)
    ev(E.VOICE_ASSISTANT_RUN_END)
    if script == "stopend":
        await asyncio.sleep(2.0)
        mark("PRESS va_stop")
        C.cli.button_command(C.keys["va_stop"])
        await asyncio.sleep(RESTART_DELAY)
        mark("PRESS va_start (start right after the stop)")
        C.script = "nevermind"
        C.cli.button_command(C.keys["va_start"])


async def handle_start(conv_id, flags, audio_settings, phrase):
    C.run_n += 1
    C.starts.append(time.time())
    mark(f"START run {C.run_n} flags={flags} script={C.script}")
    t = asyncio.get_running_loop().create_task(pipeline(C.run_n, C.script))
    C.pipeline_tasks.append(t)
    return 0


async def handle_stop(abort):
    C.stops.append(time.time())
    mark(f"STOP abort={abort} audio={C.audio_bytes}")
    if C.stop_seen is not None:
        C.stop_seen.set()


async def handle_audio(d1, d2=None):
    C.audio_bytes += len(d1)


async def handle_ann(msg):
    C.ann_finished.append(time.time())
    mark(f"ANNOUNCE_FINISHED {getattr(msg, 'success', msg)}")


async def relay_conn(cr, cw):
    """Forward one client connection to the device. With hold_eof set, the device's EOF is held back for 4 s,
    so the client is not told the device shut its send side."""
    dr, dw = await asyncio.open_connection(HOST, 6053)

    async def pump(r, w, name):
        while True:
            try:
                b = await r.read(65536)
            except Exception as e:  # noqa: BLE001
                mark(f"relay {name} read error {e!r}")
                b = b""
            if not b:
                break
            w.write(b)
        if name == "device->client" and C.hold_eof:
            mark("relay: device sent EOF, holding it back 4 s")
            await asyncio.sleep(4)
        mark(f"relay: {name} closed")
        with contextlib.suppress(Exception):
            w.close()

    await asyncio.gather(pump(cr, dw, "client->device"), pump(dr, cw, "device->client"))


async def connect(subscribe: bool = True):
    C.lost = asyncio.Event()

    async def on_stop(expected: bool) -> None:
        mark(f"API connection ended expected={expected}")
        C.lost.set()

    if not C.relay_port:
        srv = await asyncio.start_server(relay_conn, "127.0.0.1", 0)
        C.relay_port = srv.sockets[0].getsockname()[1]
    C.cli = await apiconn.connect("127.0.0.1", port=C.relay_port, on_stop=on_stop)
    ents, _ = await C.cli.list_entities_services()
    C.keys = {e.object_id: e.key for e in ents}
    if subscribe:
        C.cli.subscribe_voice_assistant(
            handle_start=handle_start,
            handle_stop=handle_stop,
            handle_audio=handle_audio,
            handle_announcement_finished=handle_ann,
        )
    mark(f"connected, subscribed={subscribe}")
    await asyncio.sleep(1.0)


async def counts():
    C.cli.button_command(C.keys["va_counts"])
    await asyncio.sleep(0.5)


RESTART_CASES = ("stopstream", "stopend", "late", "stophdr", "latehdr")


def served_runs(n0: int) -> range:
    """Runs of this repeat whose TTS URL the device must fetch."""
    if CASE in ("full", "fullend", "stoptts"):
        return range(n0 + 1, n0 + 2)
    # a RUN_END past the device's 2 s fallback lands on the next chained run and may stop it before its TTS
    if CASE == "chain" and CHAIN_SCRIPT in ("full", "fullend") and RUN_END_DELAY < 2:
        return range(n0 + 1, C.run_n + 1)
    return range(0)


async def main():
    await connect()
    no_start = short = cutfail = 0
    for rep in range(REPEAT):
        C.tag = f"{CASE}{rep}"
        C.script = CASE
        n0 = C.run_n
        stops0 = len(C.stops)
        log0 = tts_log_size()
        if CASE in (
            "nevermind",
            "full",
            "fullend",
            "stopstream",
            "stopend",
            "late",
            "stophdr",
            "latehdr",
            "stopearly",
            "stoptts",
        ):
            mark(f"=== {CASE} rep {rep}: PRESS va_start")
            C.cli.button_command(C.keys["va_start"])
            await asyncio.sleep(
                (25 if CASE in ("stopstream", "stopend", "stophdr") else 10)
                + RUN_END_DELAY
                + (RESTART_DELAY if CASE in RESTART_CASES else 0)
            )
        elif CASE in ("disc", "contdisc", "contdiscmic"):
            btn = "va_start" if CASE == "disc" else "va_start_cont"
            mark(f"=== {CASE} rep {rep}: PRESS {btn}")
            C.cli.button_command(C.keys[btn])
            await asyncio.wait_for(C.lost.wait(), 15)
            await asyncio.sleep(3)
            await connect()
        elif CASE == "chain":
            C.script = CHAIN_SCRIPT
            C.cli.number_command(C.keys["idle_restarts"], 2)
            await asyncio.sleep(1.0)
            mark(f"=== chain rep {rep}: idle_restarts=2, PRESS va_start")
            C.cli.button_command(C.keys["va_start"])
            await asyncio.sleep(15 + 3 * RUN_END_DELAY)
            mark(f"chain: {C.run_n - n0} start requests (3 expected)")
            short += C.run_n - n0 != 3
            C.cli.number_command(C.keys["idle_restarts"], 0)
        elif CASE == "cont":
            C.script = "nevermind"
            mark(f"=== cont rep {rep}: PRESS va_start_cont")
            C.cli.button_command(C.keys["va_start_cont"])
            deadline = time.monotonic() + 60
            while C.run_n - n0 < 5 and time.monotonic() < deadline:
                await asyncio.sleep(0.2)
            if C.run_n - n0 < 5:
                mark(f"cont: only {C.run_n - n0} starts in 60 s")
                short += 1
            await asyncio.sleep(2.5)
            mark("PRESS va_stop")
            pressed = time.time()
            C.cli.button_command(C.keys["va_stop"])
            await asyncio.sleep(3)
            s = C.starts[n0:]
            # 0.5 s of slack for a start request already on the wire when the press was handled
            if after := sum(t > pressed + 0.5 for t in s):
                mark(f"cont: {after} start requests after va_stop")
                short += 1
            mark(
                "cont start gaps s: "
                + " ".join(f"{b - a:.3f}" for a, b in itertools.pairwise(s))
            )
        elif CASE == "cut":
            C.cli.number_command(C.keys["idle_restarts"], 3)
            await asyncio.sleep(1.5)
            C.hold_eof = True
            mark(f"=== cut rep {rep}: PRESS va_start_cut")
            C.cli.button_command(C.keys["va_start_cut"])
            try:
                await asyncio.wait_for(C.lost.wait(), 10)
            except TimeoutError:
                mark("connection still up 10 s after the cut")
                cutfail += 1
                await C.cli.disconnect()
            await asyncio.sleep(4)
            mark(f"cut: {C.run_n - n0} start requests reached this client")
            cutfail += C.run_n != n0
            C.hold_eof = False
            await connect(subscribe=False)
            await counts()
            C.cli.number_command(C.keys["idle_restarts"], 0)
            await asyncio.sleep(0.5)
            await counts()
            await C.cli.disconnect()
            await asyncio.sleep(2)
            await connect()
        else:
            sys.exit(f"unknown case {CASE}\n{__doc__}")
        if CASE != "cut" and C.run_n == n0:
            mark(f"NO START request in rep {rep}")
            no_start += 1
        elif CASE in RESTART_CASES and C.run_n - n0 < 2 and not EXPECT_DROP:
            mark(f"no restart: {C.run_n - n0} start requests in rep {rep} (2 expected)")
            short += 1
        elif CASE == "stopearly" and len(C.stops) == stops0:
            mark(f"no stop request after va_stop in rep {rep}")
            short += 1
        elif missing := [
            n for n in served_runs(n0) if not tts_served(log0, f"{C.tag}-r{n}.flac")
        ]:
            # the announce message alone does not show playback: the device's timeout sends it too
            mark(f"TTS URL never served in rep {rep} runs {missing} (see {TTS_LOG})")
            short += 1
        elif CASE in RESTART_CASES and not tts_served(
            log0, f"{C.tag}-r{n0 + 1}.flac", "REQ"
        ):
            mark(f"TTS URL never requested in rep {rep} (see {TTS_LOG})")
            short += 1
        if EXPECT_DROP and CASE in RESTART_CASES:
            mark(
                f"EXPECT_DROP: restart {'dropped' if C.run_n - n0 < 2 else 'honoured'} in rep {rep}"
            )
        await counts()
        await asyncio.sleep(1)
    mark(
        f"DONE starts={C.run_n} stops={len(C.stops)} ann_finished={len(C.ann_finished)}"
    )
    failed = [
        t.exception()
        for t in C.pipeline_tasks
        if t.done() and not t.cancelled() and t.exception() is not None
    ]
    for e in failed:
        mark(f"PIPELINE TASK FAILED {e!r}")
    # a script still sleeping at the end never sent its last messages (a delay longer than the case's wait)
    if running := sum(not t.done() for t in C.pipeline_tasks):
        mark(f"PIPELINE TASK STILL RUNNING x{running}")
    await C.cli.disconnect()
    if C.no_stop:
        mark(f"no stop signal x{C.no_stop}")
    if (
        no_start
        or short
        or cutfail
        or C.no_stop
        or ((failed or running) and CASE != "cut")
    ):
        sys.exit(1)


asyncio.run(main())
