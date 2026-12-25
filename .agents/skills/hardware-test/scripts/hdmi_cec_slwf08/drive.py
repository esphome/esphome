"""drive.py HOST STEP...: STEP is press:Name, switch:Name:on|off, frame:SRC:DST:hex hex, or sleep:S."""

import asyncio
import pathlib
import sys

from aioesphomeapi import ButtonInfo, SwitchInfo

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from apiconn import connect  # noqa: E402


async def main() -> None:
    c = await connect(sys.argv[1])
    ents, svcs = await c.list_entities_services()
    buttons = {e.name: e for e in ents if isinstance(e, ButtonInfo)}
    switches = {e.name: e for e in ents if isinstance(e, SwitchInfo)}
    svc = {s.name: s for s in svcs}
    for step in sys.argv[2:]:
        kind, _, rest = step.partition(":")
        if kind == "press":
            c.button_command(buttons[rest].key)
        elif kind == "switch":
            name, on = rest.rsplit(":", 1)
            c.switch_command(switches[name].key, on == "on")
        elif kind == "frame":
            s, d, data = rest.split(":")
            await c.execute_service(
                svc["send_frame"],
                {
                    "source": int(s, 16),
                    "destination": int(d, 16),
                    "data": [int(x, 16) for x in data.split()],
                },
            )
        elif kind == "sleep":
            await asyncio.sleep(float(rest))
            continue
        else:
            sys.exit(f"unknown step {step}")
        print("did", step, flush=True)
        await asyncio.sleep(0.3)
    await asyncio.sleep(0.5)
    await c.disconnect()


asyncio.run(main())
