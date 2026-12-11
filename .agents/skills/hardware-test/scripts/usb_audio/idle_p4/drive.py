"""drive.py HOST BASEURL PHASE[*N]...: runs the phases over the plaintext API, marking each one in the device log.

beep op: ("beep", target, ms, freq, endmode, gap, ms2, freq2, end2); target 2 = the USB speaker directly (rcommon),
1 = rs_media, 0 = rs_ann (mcommon). endmode 0 none, 1 drain, 2 finish, 3 stop; gap -1 = no second write.
BASEURL serves the FLAC files (speaker_idle/mkmedia.py output).
"""

import asyncio
import sys
import time

from aioesphomeapi import APIClient, MediaPlayerCommand, MediaPlayerInfo

HOST, BASE = sys.argv[1], sys.argv[2].rstrip("/")
ONLY = sys.argv[3:]
BEEP_ARGS = ("target", "ms", "freq", "endmode", "gap", "ms2", "freq2", "end2")
W = ("waitidle",)


def B(t, end, gap=-1, end2=1, ms=1000, ms2=1000):
    return ("beep", t, ms, 1000.0, end, gap, ms2, 1500.0, end2)


PHASES = {
    # rcommon: the USB speaker driven directly (24-bit)
    "u_none": [B(2, 0), ("wait", 3)],
    "u_drain": [B(2, 1), ("wait", 3)],
    "u_finish": [B(2, 2), ("wait", 3)],
    "u_dw0": [B(2, 1, 0), ("wait", 4)],
    "u_dw10": [B(2, 1, 10), ("wait", 4)],
    "u_dw40": [B(2, 1, 40), ("wait", 4)],
    "u_dw200": [B(2, 1, 200), ("wait", 4)],
    "u_dw1500": [B(2, 1, 1500), ("wait", 5)],
    "u_fin_idle": [B(2, 1), ("wait", 2), ("usb", 0), ("wait", 2)],
    "u_stop_idle": [B(2, 0), ("wait", 2), ("usb", 1), ("wait", 2)],
    "u_stop_play": [B(2, 0, ms=3000), ("wait", 1.5), ("usb", 1), ("wait", 3)],
    "u_short": [B(2, 1, ms=7), ("wait", 2)],
    # through the resampler (rs_media in rcommon, rs_media and the router in mcommon)
    "rs_none": [B(1, 0), ("wait", 3)],
    "rs_drain": [B(1, 1), ("wait", 3)],
    "rs_dw0": [B(1, 1, 0), ("wait", 4)],
    "ann_none": [B(0, 0), ("wait", 3)],
    "ann_drain": [B(0, 1), ("wait", 3)],
    # media player
    "media_one": [("play", "a48.flac"), W, ("wait", 1.5)],
    "media_two": [("play", "a48.flac"), ("enqueue", "b48.flac"), W, ("wait", 1.5)],
    "gaps": [
        ("play", "a48.flac"),
        ("enqueue", "b48.flac"),
        ("enqueue", "a48.flac"),
        ("enqueue", "b48.flac"),
        W,
        ("wait", 1.5),
    ],
    "rate_change": [("play", "c44.flac"), ("enqueue", "a48.flac"), W, ("wait", 1.5)],
    "ann_after_media": [
        ("play", "a48.flac"),
        W,
        ("wait", 1.2),
        ("ann", "ann.flac"),
        W,
        ("wait", 1.5),
    ],
    "mixer_concurrent": [
        ("play", "long48.flac"),
        ("wait", 2),
        B(0, 1),
        W,
        ("wait", 1.5),
    ],
    "router": [
        ("play", "long48.flac"),
        ("wait", 2),
        ("route", 1),
        ("wait", 2),
        ("route", 0),
        W,
        ("wait", 1.5),
        ("route", 1),
        ("wait", 1),
        ("play", "a48.flac"),
        W,
        ("wait", 1.5),
        ("route", 0),
        ("wait", 1),
    ],
    "mp_stop": [("play", "long48.flac"), ("wait", 2), ("stop",), ("wait", 2)],
    "idle_wait": [("wait", 20)],
}
if bad := [n.split("*")[0] for n in ONLY if n.split("*")[0] not in PHASES]:
    sys.exit(f"unknown phase {bad}; valid: {list(PHASES)}")


async def main() -> None:
    c = APIClient(HOST, 6053, None)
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
    c.media_player_command(player.key, volume=0.5)
    c.media_player_command(player.key, command=MediaPlayerCommand.UNMUTE)
    await asyncio.sleep(0.5)

    async def waitidle() -> None:
        for want_idle, secs, what in ((False, 8, "left IDLE"), (True, 60, "went idle")):
            end = time.monotonic() + secs
            while (int(st["v"] or 0) == 1) != want_idle:
                if time.monotonic() > end:
                    sys.exit(f"player never {what}")
                await asyncio.sleep(0.05)

    def url(op: tuple) -> str:
        return f"{BASE}/{op[1]}"

    t0 = time.monotonic()
    seq = []
    for item in ONLY:
        name, _, rep = item.partition("*")
        seq += [name] * int(rep or 1)
    for name in seq:
        print(f"{time.monotonic() - t0:7.2f} PHASE {name}", flush=True)
        await c.execute_service(sv["mark"], {"label": name})
        await asyncio.sleep(0.3)
        for op in PHASES[name]:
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
                    sv["beep"], dict(zip(BEEP_ARGS, op[1:], strict=False))
                )
            elif k == "usb":
                await c.execute_service(sv["usbcall"], {"what": op[1]})
            elif k == "play":
                c.media_player_command(player.key, media_url=url(op))
            elif k == "enqueue":
                c.media_player_command(
                    player.key, media_url=url(op), command=MediaPlayerCommand.ENQUEUE
                )
            elif k == "ann":
                c.media_player_command(player.key, media_url=url(op), announcement=True)
            elif k == "route":
                await c.execute_service(sv["route"], {"out": op[1]})
            elif k == "stop":
                c.media_player_command(player.key, command=MediaPlayerCommand.STOP)
    await c.execute_service(sv["mark"], {"label": "end"})
    await asyncio.sleep(0.5)
    await c.disconnect()


asyncio.run(main())
