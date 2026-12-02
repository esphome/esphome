"""2M PHY step driver for phy-c3.yaml: phy.py HOST OUT STEP...  (env API_KEY, DONGLE_CMD)

Steps: c:NAME connect+discover+disconnect, h:NAME connect and hold, d:NAME disconnect,
k:CMD dongle command, s:SERVICE[:k=v,...] API action (v '@NAME' becomes the peer MAC), w:SECS sleep,
a:SECS count raw adverts per advertised name for SECS, m:TEXT mark in the log.
"""

import asyncio
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from apiconn import connect  # noqa: E402
from drive import Drv, adv_name, api_lost  # noqa: E402


def mac(a: int) -> str:
    return ":".join(f"{(a >> (8 * i)) & 0xFF:02X}" for i in range(5, -1, -1))


async def main() -> None:
    host, out = sys.argv[1], sys.argv[2]
    cli = await connect(host, on_stop=api_lost)
    d = Drv(cli, out)
    await d.start()
    svcs = {s.name: s for s in (await cli.list_entities_services())[1]}
    counts: dict[str, int] = {}

    def on_adv(m) -> None:
        for a in m.advertisements:
            n = adv_name(bytes(a.data))
            if n:
                counts[n] = counts.get(n, 0) + 1

    cli.subscribe_bluetooth_le_raw_advertisements(on_adv)
    await asyncio.sleep(3)
    for st in sys.argv[3:]:
        kind, _, arg = st.partition(":")
        d.log.write(f"{time.time():.3f} STEP {st}\n")
        if kind == "c":
            d.rec(step=st, **await d.attempt(arg))
        elif kind == "h":
            d.hold = True
            d.rec(step=st, **await d.attempt(arg))
            d.hold = False
        elif kind == "d":
            d.rec(step=st, disc_exc=await d.disconnect(arg))
        elif kind == "k":
            d.cmd(arg)
            d.rec(step=st)
            await asyncio.sleep(0.5)
        elif kind == "s":
            name, _, kv = arg.partition(":")
            data = {}
            for p in filter(None, kv.split(",")):
                k, _, v = p.partition("=")
                if v.startswith("@"):
                    v = mac(d.peers[v[1:]][0])
                elif v.lstrip("-").isdigit():
                    v = int(v)
                data[k] = v
            await cli.execute_service(svcs[name], data)
            d.rec(step=st, data=data)
            await asyncio.sleep(1)
        elif kind == "w":
            await asyncio.sleep(float(arg))
        elif kind == "a":
            counts.clear()
            await asyncio.sleep(float(arg))
            d.rec(
                step=st,
                adverts=dict(sorted(counts.items())),
                total=sum(counts.values()),
            )
        elif kind == "m":
            d.rec(step=st)
        else:
            sys.exit(f"unknown step {st}")
    await cli.disconnect()


asyncio.run(main())
