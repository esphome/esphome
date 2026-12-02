"""wait_load.py IP MAX_S [WATTS] [NAME]: exit 0 once the power sensor (NAME, default "Power" or "<prefix> Power")
reads over WATTS (default 20, a load that switches itself on, such as a compressor), 1 after MAX_S, 2 at once when no
power sensor matches or the API key is wrong. API_KEY selects Noise."""

import asyncio
import contextlib
import pathlib
import sys
import time

from aioesphomeapi import SensorInfo

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from apiconn import connect  # noqa: E402

IP, MAX = sys.argv[1], float(sys.argv[2])
WATTS = float(sys.argv[3]) if len(sys.argv) > 3 else 20
NAME = sys.argv[4] if len(sys.argv) > 4 else None


def is_power(name: str) -> bool:
    if NAME:
        return name == NAME
    return name == "Power" or (
        name.endswith(" Power")
        and not name.endswith(("Apparent Power", "Reactive Power"))
    )


async def wait_once(left: float) -> None:
    """One connection: wait up to LEFT s for Power > WATTS; raises TimeoutError (or a link error) otherwise."""
    c = await connect(IP, tries=5, timeout=15)
    try:
        ents, _ = await asyncio.wait_for(c.list_entities_services(), 60)
        key = next(
            (e.key for e in ents if isinstance(e, SensorInfo) and is_power(e.name)),
            None,
        )
        if key is None:
            print(f"no power sensor named {NAME or 'Power or <prefix> Power'}")
            sys.exit(2)
        hit = asyncio.Event()
        c.subscribe_states(
            lambda s: (
                hit.set() if s.key == key and getattr(s, "state", 0) > WATTS else None
            )
        )
        await asyncio.wait_for(hit.wait(), left)
    finally:
        with contextlib.suppress(Exception):
            await asyncio.wait_for(c.disconnect(), 5)


async def main() -> int:
    t0 = time.monotonic()
    while (left := MAX - (time.monotonic() - t0)) > 0:
        try:
            # reconnect every 5 min: a silently dead connection would otherwise hide the load
            # wait_for also bounds connecting and listing, so MAX_S is the whole budget
            await asyncio.wait_for(wait_once(min(300, left)), left)
        except (Exception, SystemExit) as e:  # noqa: BLE001  timeouts and dropped links: reconnect
            # no power sensor, or a fatal connect error such as a wrong key: retrying cannot help
            if isinstance(e, SystemExit) and (
                e.code == 2 or " tries:" not in str(e.code)
            ):
                if e.code != 2:
                    print(e.code)
                sys.exit(2)
            print(f"{time.monotonic() - t0:.0f} s: {type(e).__name__}: {e}", flush=True)
            await asyncio.sleep(min(5, max(0, MAX - (time.monotonic() - t0))))
        else:
            print(f"load on after {time.monotonic() - t0:.0f} s")
            return 0
    return 1


sys.exit(asyncio.run(main()))
