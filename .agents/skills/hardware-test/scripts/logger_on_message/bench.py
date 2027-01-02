"""bench.py HOST OUT [ROUNDS]: press Bench with no log subscriber, then subscribe and press Report; writes OUT-bench.txt."""

import asyncio
import pathlib
import sys

from aioesphomeapi import ButtonInfo, LogLevel

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
from apiconn import connect, log_text

HOST, OUT = sys.argv[1], sys.argv[2]
ROUNDS = int(sys.argv[3]) if len(sys.argv) > 3 else 2


async def main() -> None:
    out = pathlib.Path(OUT + "-bench.txt").open("w", encoding="utf-8")  # noqa: SIM115
    for rnd in range(ROUNDS):
        c = await connect(HOST)
        info = await c.device_info()
        ents, _ = await c.list_entities_services()
        btns = {e.name: e.key for e in ents if isinstance(e, ButtonInfo)}
        out.write(f"# round {rnd} {info.name} {info.compilation_time}\n")
        c.button_command(btns["Bench"])
        await asyncio.sleep(25)
        done = asyncio.Event()

        def on_log(m, done: asyncio.Event = done) -> None:
            t = log_text(m)
            if "[obs" in t:
                out.write(t + "\n")
                out.flush()
                if "RESEND" in t:
                    done.set()

        c.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)
        await asyncio.sleep(1)
        c.button_command(btns["Report"])
        await asyncio.wait_for(done.wait(), 20)
        await c.disconnect()
        await asyncio.sleep(2)
    out.close()


asyncio.run(main())
