"""drive_nd.py HOST PLAN OUT: set duco mode selects over the API at fixed times (ducond.hpp box, esphome#23397).

PLAN n1: node 1 only (CNT2, MAN2x3, AUTO). m397: one write per node 1, 2, 3, 4, 5 (no mode), 9 (absent).
Each line: elapsed seconds, select object_id, option. The checks run on the serial capture (check_nd.py).
"""

import asyncio
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from aioesphomeapi import SelectInfo  # noqa: E402
from apiconn import connect  # noqa: E402

HOST, PLAN, OUT = sys.argv[1:4]
PLANS = {
    "n1": [
        (40, "mode", "CNT2"),
        (80, "mode", "MAN2x3"),
        (120, "mode", "AUTO"),
        (160, "mode", "MAN1"),
    ],
    "m397": [
        (40, "mode", "CNT2"),
        (55, "mode_n2", "AUTO"),
        (70, "mode_n3", "MAN1x2"),
        (85, "mode_n4", "MAN2"),
        (100, "mode_n5", "MAN1"),
        (115, "mode_n9", "MAN3"),
        (160, "mode_n4", "EMPT"),
        (175, "mode_n2", "MAN3x3"),
    ],
    "none": [],
}


async def main() -> None:
    with pathlib.Path(OUT).open("w", encoding="utf-8") as out:
        cli = await connect(HOST)
        ents, _ = await cli.list_entities_services()
        sel = {e.object_id: e for e in ents if isinstance(e, SelectInfo)}
        out.write("SELECTS " + " ".join(sorted(sel)) + "\n")
        t0 = time.monotonic()
        for at, oid, opt in PLANS[PLAN]:
            await asyncio.sleep(max(0, at - (time.monotonic() - t0)))
            cli.select_command(sel[oid].key, opt)
            out.write(f"{time.monotonic() - t0:.1f} SET {oid} {opt}\n")
            out.flush()
        await asyncio.sleep(5)
        await cli.disconnect()
        out.write("DONE\n")


asyncio.run(main())
