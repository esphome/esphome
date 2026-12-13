"""Volume hammer over the native API: COUNT volume changes on one media player at random intervals.

usage: volhammer.py HOST COUNT OUT.csv [--entity Player] [--min-s 0.2] [--max-s 5] [--lo 0.1] [--hi 1.0]
       [--mute-every N] [--pause-every N] [--stop-on-idle] [--for SECONDS] [--seed N]

Mixes small steps (1 to 5 %) and jumps anywhere in lo..hi on one connection, with optional mute/unmute and
pause/resume every N changes. Logs each command and every state of the entity with epoch times to OUT.csv. With
--stop-on-idle it stops once the player leaves PLAYING unasked (the volume stall ends with the player going IDLE).
--for stops it after SECONDS, before the stream ends on its own. Exits non-zero if the player is not PLAYING
within 10 s of connecting, or if it left PLAYING unasked or did not resume after a pause (with or without
--stop-on-idle), so use --for to stop before the stream ends.
API_KEY in the env selects Noise (see apiconn.py).
"""

import argparse
import asyncio
from pathlib import Path
import random
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from aioesphomeapi import MediaPlayerCommand, MediaPlayerInfo  # noqa: E402
from apiconn import connect  # noqa: E402


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("count", type=int)
    ap.add_argument("out")
    ap.add_argument("--entity", default="Player")
    ap.add_argument("--min-s", type=float, default=0.2)
    ap.add_argument("--max-s", type=float, default=5.0)
    ap.add_argument("--lo", type=float, default=0.1)
    ap.add_argument("--hi", type=float, default=1.0)
    ap.add_argument("--mute-every", type=int, default=0)
    ap.add_argument("--pause-every", type=int, default=0)
    ap.add_argument("--stop-on-idle", action="store_true")
    ap.add_argument("--for", dest="for_s", type=float)
    ap.add_argument("--seed", type=int)
    a = ap.parse_args()
    rnd = random.Random(a.seed)
    with Path(a.out).open("w", encoding="utf-8", buffering=1) as f:

        def log(kind: str, value: str) -> None:
            f.write(f"{time.time():.3f},{kind},{value}\n")

        f.write("t,kind,value\n")
        c = await connect(a.host)
        ents, _ = await c.list_entities_services()
        players = [e for e in ents if isinstance(e, MediaPlayerInfo)]
        if (mp := next((e for e in players if e.name == a.entity), None)) is None:
            sys.exit(f"no media player {a.entity!r}; have {[e.name for e in players]}")
        st = {"state": None, "expect_idle": False, "idle_at": None}

        def on_state(s) -> None:
            if getattr(s, "key", None) != mp.key:
                return
            name = getattr(s.state, "name", str(s.state))
            log("state", f"{name} vol={s.volume:.2f} muted={s.muted}")
            if st["state"] == "PLAYING" and name != "PLAYING" and not st["expect_idle"]:
                st["idle_at"] = time.time()
            st["state"] = name

        def cmd(kind: str, value: str, **kw) -> None:
            c.media_player_command(mp.key, **kw)
            log(kind, value)

        c.subscribe_states(on_state)
        # volume changes with no stream are no test: require PLAYING first
        for _ in range(20):
            if st["state"] == "PLAYING":
                break
            await asyncio.sleep(0.5)
        else:
            await c.disconnect()
            sys.exit(f"FAIL: player not PLAYING (state {st['state']}), no stream")
        vol = 0.5
        end = time.time() + a.for_s if a.for_s else None
        for i in range(1, a.count + 1):
            await asyncio.sleep(rnd.uniform(a.min_s, a.max_s))
            if end and time.time() > end:
                print(f"END: --for reached after {i - 1} changes", flush=True)
                break
            if a.stop_on_idle and st["idle_at"]:
                print(
                    f"STOP: player left PLAYING at {st['idle_at']:.2f} after {i - 1} changes",
                    flush=True,
                )
                break
            if rnd.random() < 0.6:
                vol = min(
                    a.hi, max(a.lo, vol + rnd.choice([-1, 1]) * rnd.randint(1, 5) / 100)
                )
            else:
                vol = round(rnd.uniform(a.lo, a.hi), 2)
            cmd("vol", f"{vol:.2f}", volume=vol)
            if a.mute_every and i % a.mute_every == 0:
                cmd("mute", "1", command=MediaPlayerCommand.MUTE)
                await asyncio.sleep(rnd.uniform(0.1, 1.5))
                cmd("mute", "0", command=MediaPlayerCommand.UNMUTE)
            if a.pause_every and i % a.pause_every == 0:
                st["expect_idle"] = True
                cmd("pause", "1", command=MediaPlayerCommand.PAUSE)
                await asyncio.sleep(rnd.uniform(0.5, 3))
                cmd("pause", "0", command=MediaPlayerCommand.PLAY)
                await asyncio.sleep(2)
                st["expect_idle"] = False
                # a player that did not resume is a failure, not a pause
                if st["state"] != "PLAYING" and not st["idle_at"]:
                    st["idle_at"] = time.time()
            if i % 25 == 0:
                print(f"{i} changes, state {st['state']}", flush=True)
        await asyncio.sleep(1)
        await c.disconnect()
        if st["idle_at"]:
            sys.exit(
                f"FAIL: player left PLAYING at {st['idle_at']:.2f} (state {st['state']})"
            )


asyncio.run(main())
