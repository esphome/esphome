"""drive.py HOST STEP...: press template buttons over the API and print the device log lines.

STEP is press:<button name>, sleep:<seconds> or wait:<regex>[:timeout] (waits for a log line matching regex;
exits 1 at the first wait that times out).
API_KEY in the env. Prints every log line to stdout.
"""

import asyncio
import contextlib
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from aioesphomeapi import ButtonInfo, LogLevel  # noqa: E402
from apiconn import connect, log_text  # noqa: E402


async def main() -> None:
    host, steps = sys.argv[1], sys.argv[2:]
    cli = await connect(host)
    entities, _ = await cli.list_entities_services()
    buttons = {e.name: e.key for e in entities if isinstance(e, ButtonInfo)}
    lines: list[str] = []
    new_line = asyncio.Event()

    def on_log(msg) -> None:
        t = log_text(msg)
        lines.append(t)
        print(t, flush=True)
        new_line.set()

    cli.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)
    await asyncio.sleep(0.5)
    for step in steps:
        kind, _, arg = step.partition(":")
        if kind == "press":
            print(f"## press {arg}", flush=True)
            cli.button_command(buttons[arg])
        elif kind == "sleep":
            await asyncio.sleep(float(arg))
        elif kind == "wait":
            pat, _, tmo = (
                arg.rpartition(":") if re.search(r":\d+$", arg) else (arg, "", "")
            )
            rx = re.compile(pat)
            start = len(lines)
            deadline = asyncio.get_running_loop().time() + float(tmo or 120)
            while not any(rx.search(t) for t in lines[start:]):
                new_line.clear()
                left = deadline - asyncio.get_running_loop().time()
                if left <= 0:
                    print(f"## TIMEOUT waiting for {pat}", flush=True)
                    await cli.disconnect()
                    sys.exit(1)
                with contextlib.suppress(TimeoutError):
                    await asyncio.wait_for(new_line.wait(), left)
    await asyncio.sleep(0.5)
    await cli.disconnect()


asyncio.run(main())
