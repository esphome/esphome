"""restart.py HOST: press the Restart button over the API."""

import asyncio
import sys

from aioesphomeapi import APIClient, ButtonInfo


async def main():
    c = APIClient(sys.argv[1], 6053, None)
    await c.connect(login=True)
    ents, _ = await c.list_entities_services()
    c.button_command(
        next(e for e in ents if isinstance(e, ButtonInfo) and e.name == "Restart").key
    )
    await asyncio.sleep(1)
    await c.disconnect()


asyncio.run(main())
