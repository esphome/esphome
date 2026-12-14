"""libhold.py HOST SECONDS: hold an aioesphomeapi client subscribed to states and report every stop of the connection.

API_KEY selects Noise. Freeze it with `kill -STOP <pid>` to make a real client unresponsive. DEBUG=1 prints the
library's debug log (its own PingRequest times); run it with the Python of a venv that has a client PR installed.
After a freeze, `held` is when this client noticed the drop; the device log has when the device closed it.
"""

import asyncio
import logging
import os
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from apiconn import connect  # noqa: E402


def stamp() -> str:
    return time.strftime("%H:%M:%S")


async def main() -> None:
    host, secs = sys.argv[1], float(sys.argv[2])
    if os.environ.get("DEBUG"):
        logging.basicConfig(
            level=logging.DEBUG,
            format="%(asctime)s %(name)s %(message)s",
            datefmt="%H:%M:%S",
        )
        for name in ("asyncio", "zeroconf"):
            logging.getLogger(name).setLevel(logging.WARNING)
    stops = []

    async def on_stop(expected: bool) -> None:
        stops.append((round(time.monotonic() - t0, 1), expected))
        print(f"{stamp()} STOP expected={expected}", flush=True)

    t0 = time.monotonic()
    c = await connect(host, on_stop=on_stop)
    t0 = time.monotonic()  # time the connection, not the connect retries
    stops.clear()
    info = await c.device_info()
    print(f"{stamp()} connected to {info.name}", flush=True)
    c.subscribe_states(lambda s: None)
    await asyncio.sleep(secs)
    # a thaw after SECONDS leaves the close queued behind the due timer; let it run first
    await asyncio.sleep(1)
    # every stop before our own disconnect; held is up to the first one
    held = stops[0][0] if stops else secs
    print(f"RESULT libhold host={info.name} held={held}s stops={stops}", flush=True)
    await c.disconnect()


asyncio.run(main())
