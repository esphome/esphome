"""simctl.py HOST ACTION [k=v ...]: call one genisim API action with integer arguments."""

import asyncio
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from apiconn import connect  # noqa: E402


async def main() -> None:
    host, action = sys.argv[1], sys.argv[2]
    args = {k: int(v) for k, v in (a.split("=", 1) for a in sys.argv[3:])}
    c = await connect(host)
    try:
        _, services = await c.list_entities_services()
        svc = next((s for s in services if s.name == action), None)
        if svc is None:
            sys.exit(f"no action {action}")
        if (want := {a.name for a in svc.args}) != set(args):
            sys.exit(f"{action} takes {sorted(want)}, got {sorted(args)}")
        await c.execute_service(svc, args)
        await asyncio.sleep(0.3)
    finally:
        await c.disconnect()
    print("ok", action, args)


asyncio.run(main())
