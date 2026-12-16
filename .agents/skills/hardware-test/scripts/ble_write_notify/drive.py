"""drive.py CENTRAL_IP PERI_IP OUT: write/notify round, peripheral restart, round, peripheral drop, round."""

import asyncio
from pathlib import Path
import sys
import time
from typing import TextIO

from aioesphomeapi import APIClient, ButtonInfo, SwitchInfo
from apiconn import connect


def log(out: TextIO, s: str) -> None:
    out.write(f"{time.strftime('%H:%M:%S')} {s}\n")
    out.flush()


async def keys(c: APIClient) -> dict[str, int]:
    ents, _ = await c.list_entities_services()
    return {e.name: e.key for e in ents if isinstance(e, (ButtonInfo, SwitchInfo))}


async def round_(c: APIClient, k: dict[str, int], tag: str, out: TextIO) -> None:
    log(out, f"ROUND {tag} start")
    if "H Run" in k:  # helper build only
        c.button_command(k["H Run"])
        log(out, "press H Run")
        await asyncio.sleep(4)
    for b in ("W Rsp", "W Nr", "W Missing"):
        c.button_command(k[b])
        log(out, f"press {b}")
        await asyncio.sleep(3)
    for s in ("O Nr", "O Rsp", "O Missing"):
        for st in (True, False):
            c.switch_command(k[s], st)
            log(out, f"switch {s} {st}")
            await asyncio.sleep(3)
    log(out, f"ROUND {tag} end")


async def main(cip: str, pip: str, outp: str) -> None:
    with Path(outp).open("a", encoding="utf-8") as out:
        c = await connect(cip)
        k = await keys(c)
        log(out, f"central entities {sorted(k)}")
        await asyncio.sleep(20)  # let the link and the notify registration settle
        await round_(c, k, "R1", out)
        await asyncio.sleep(10)
        for i, (btn, settle) in enumerate((("P Restart", 40), ("P Drop", 25)), start=2):
            pc = await connect(pip)
            pc.button_command((await keys(pc))[btn])
            log(out, f"peripheral press {btn}")
            await asyncio.sleep(1)
            await pc.disconnect()
            await asyncio.sleep(settle)
            await round_(c, k, f"R{i}", out)
            await asyncio.sleep(10)
        await c.disconnect()
        log(out, "DRIVER DONE")


asyncio.run(main(*sys.argv[1:4]))
