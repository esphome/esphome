"""Speaker idle stack driver: runs the phase list on one API connection.

usage: drive.py HOST BASEURL [PHASE ...]   (env API_KEY for Noise; default plaintext)
Device needs the api actions mark(label), beep(target, ms, amp, freq, endmode), route(out) and a speaker_source player.
"""

import asyncio
import os
import sys
import time

from aioesphomeapi import APIClient, MediaPlayerCommand, MediaPlayerInfo

HOST, BASE = sys.argv[1], sys.argv[2].rstrip("/")
ONLY = sys.argv[3:]

# fmt: off
W = ("waitidle",)  # wait until the player leaves IDLE, then until it is IDLE again
PHASES = {
    "beep_none": [("beep", 0, 1000, 6000, 1000.0, 0), ("wait", 3)],
    "beep_resume": [("beep", 0, 1000, 6000, 1000.0, 0), ("wait", 3)],
    "beep_drain": [("beep", 0, 1000, 6000, 1000.0, 1), ("wait", 3)],
    "beep_finish": [("beep", 0, 1000, 6000, 1000.0, 2), ("wait", 3)],
    "media_two": [("play", "a48.flac"), ("enqueue", "b48.flac"), W, ("wait", 1.5)],
    "rate_change": [("play", "c44.flac"), ("enqueue", "a48.flac"), W, ("wait", 1.5)],
    "c44_alone": [("play", "c44.flac"), W, ("wait", 1.5)],
    # announcement once the media has played out (about 0.65 s after the player goes idle), then one in its tail
    "ann_after_media": [("play", "a48.flac"), W, ("wait", 1.2), ("ann", "ann.flac"), W, ("wait", 1.5)],
    "ann_in_tail": [("play", "a48.flac"), W, ("wait", 0.1), ("ann", "ann.flac"), W, ("wait", 1.5)],
    "mixer_concurrent": [("play", "long48.flac"), ("wait", 2), ("beep", 0, 1000, 3000, 1000.0, 1), W, ("wait", 1.5)],
    "router": [("play", "long48.flac"), ("wait", 2), ("route", 1), ("wait", 2), ("route", 0), W, ("wait", 1.5),
               ("route", 1), ("wait", 1), ("play", "a48.flac"), W, ("wait", 1.5), ("route", 0), ("wait", 1)],
    "stop": [("play", "long48.flac"), ("wait", 2), ("stop",), ("wait", 2)],
    "gaps": [("play", "a48.flac"), ("enqueue", "b48.flac"), ("enqueue", "a48.flac"), ("enqueue", "b48.flac"), W,
             ("wait", 1.5)],
}
EXTRA = {
    # announcement source written and left alone (no drain or finish) while media plays
    # media chain driven directly (no speaker_source): idle, switch while idle, play on the new output, drain
    "router_idle": [("beep", 1, 1000, 6000, 440.0, 0), ("wait", 3), ("route", 1), ("wait", 1),
                    ("beep", 1, 1000, 6000, 440.0, 0), ("wait", 3), ("route", 0), ("wait", 1),
                    ("beep", 1, 1000, 6000, 440.0, 1), ("wait", 3)],
    # 44.1 kHz beep into the announcement resampler, so its resampling task runs (needs the beeprate action)
    "beep44_none": [("beeprate", 44100), ("beep", 0, 1000, 6000, 1000.0, 0), ("wait", 3), ("beeprate", 48000)],
    "beep44_drain": [("beeprate", 44100), ("beep", 0, 1000, 6000, 1000.0, 1), ("wait", 3), ("beeprate", 48000)],
    "mixer_conc_none": [("play", "long48.flac"), ("wait", 2), ("beep", 0, 1000, 3000, 1000.0, 0), W, ("wait", 1.5)],
}
# fmt: on


if bad := [n for n in ONLY if n not in PHASES and n not in EXTRA]:
    sys.exit(f"unknown phase {bad}; valid: {[*PHASES, *EXTRA]}")


async def main() -> None:
    c = APIClient(HOST, 6053, None, noise_psk=os.environ.get("API_KEY"))
    await c.connect(login=True)
    ents, svcs = await c.list_entities_services()
    player = next(e for e in ents if isinstance(e, MediaPlayerInfo))
    sv = {s.name: s for s in svcs}
    st = {"v": None}
    c.subscribe_states(
        lambda s: (
            st.__setitem__("v", s.state)
            if getattr(s, "key", None) == player.key
            else None
        )
    )
    # the analyzer thresholds assume volume 0.5 unmuted; a saved player state may differ
    c.media_player_command(player.key, volume=0.5)
    c.media_player_command(player.key, command=MediaPlayerCommand.UNMUTE)
    await asyncio.sleep(0.5)

    async def waitidle() -> None:
        for want_idle, secs, what in ((False, 6, "left IDLE"), (True, 40, "went idle")):
            end = time.monotonic() + secs
            while (int(st["v"] or 0) == 1) != want_idle:  # 1 = IDLE
                if time.monotonic() > end:
                    sys.exit(f"player never {what}")
                await asyncio.sleep(0.05)

    t0 = time.monotonic()
    for name in ONLY or PHASES:
        print(f"{time.monotonic() - t0:7.2f} PHASE {name}", flush=True)
        await c.execute_service(sv["mark"], {"label": name})
        await asyncio.sleep(0.3)
        for op in {**PHASES, **EXTRA}[name]:
            k = op[0]
            if k == "wait":
                await asyncio.sleep(op[1])
                continue
            if k == "waitidle":
                await waitidle()
                continue
            print(f"{time.monotonic() - t0:7.2f}   {op}", flush=True)
            if k == "beep":
                await c.execute_service(
                    sv["beep"],
                    dict(
                        zip(
                            ("target", "ms", "amp", "freq", "endmode"),
                            op[1:],
                            strict=True,
                        )
                    ),
                )
            elif k == "play":
                c.media_player_command(player.key, media_url=f"{BASE}/{op[1]}")
            elif k == "enqueue":
                c.media_player_command(
                    player.key,
                    media_url=f"{BASE}/{op[1]}",
                    command=MediaPlayerCommand.ENQUEUE,
                )
            elif k == "ann":
                c.media_player_command(
                    player.key, media_url=f"{BASE}/{op[1]}", announcement=True
                )
            elif k == "beeprate":
                await c.execute_service(sv["beeprate"], {"rate": op[1]})
            elif k == "route":
                await c.execute_service(sv["route"], {"out": op[1]})
            elif k == "stop":
                c.media_player_command(player.key, command=MediaPlayerCommand.STOP)
    await c.execute_service(sv["mark"], {"label": "end"})
    await asyncio.sleep(0.5)
    await c.disconnect()


asyncio.run(main())
