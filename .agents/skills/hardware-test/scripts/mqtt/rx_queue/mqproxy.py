"""TCP proxy between the device and mosquitto that can cut the link inside a PUBLISH.

mqproxy.py LISTEN_HOST LISTEN_PORT UP_HOST UP_PORT CTRL_PORT LOG
Control (127.0.0.1:CTRL_PORT, one line): "cut SUFFIX NBYTES PAUSE_S" arms a cut: the next broker-to-device
PUBLISH whose topic ends in SUFFIX is forwarded only up to NBYTES of the packet, then after PAUSE_S both sides
are closed. "drop PREFIX" closes the device links whose CONNECT client id starts with PREFIX (a bare "drop" closes
every link, which also disturbs other boards' runs on the same proxy). Replies "ok".
"""

import asyncio
import pathlib
import sys
import time

LH, LP, UH, UP, CP, LOG = (
    sys.argv[1],
    int(sys.argv[2]),
    sys.argv[3],
    int(sys.argv[4]),
    int(sys.argv[5]),
    sys.argv[6],
)
logf = pathlib.Path(LOG).open("a", encoding="utf-8")  # noqa: SIM115
# armed: (topic suffix, bytes, pause) of the next cut; n: connections so far
state = {"armed": None, "n": 0}
conns = {}


def log(s):
    logf.write(f"{time.strftime('%H:%M:%S')} {s}\n")
    logf.flush()


async def pump_up(r, w, dw):
    first = True
    try:
        while data := await r.read(4096):
            if first:
                first = False
                try:
                    # CONNECT: fixed header, remaining length, protocol name, level, flags, keepalive, [props], client id
                    i = 1
                    while data[i] & 128:
                        i += 1
                    i += 1
                    pl = (data[i] << 8) | data[i + 1]
                    i += 2 + pl
                    level = data[i]
                    i += 4
                    if level == 5:
                        i += 1 + data[i]
                    cl = (data[i] << 8) | data[i + 1]
                    conns[dw] = data[i + 2 : i + 2 + cl].decode(errors="replace")
                except IndexError:
                    pass
            w.write(data)
            await w.drain()
    except OSError:
        pass
    w.close()


async def pump_down(r, w, dw, cid):
    """broker -> device, parsing MQTT packets so a cut lands inside a chosen PUBLISH"""
    buf = b""
    try:
        while True:
            data = await r.read(8192)
            if not data:
                break
            buf += data
            out = b""
            while True:
                if len(buf) < 2:
                    break
                mult, rl, i = 1, 0, 1
                ok = False
                while i < len(buf) and i < 5:
                    b = buf[i]
                    rl += (b & 127) * mult
                    mult *= 128
                    i += 1
                    if not b & 128:
                        ok = True
                        break
                if not ok or len(buf) < i + rl:
                    break
                pkt, buf = buf[: i + rl], buf[i + rl :]
                if state["armed"] and (pkt[0] >> 4) == 3:
                    tl = (pkt[i] << 8) | pkt[i + 1]
                    topic = pkt[i + 2 : i + 2 + tl].decode(errors="replace")
                    suffix, nb, pause = state["armed"]
                    if topic.endswith(suffix):
                        state["armed"] = None
                        w_now = out + pkt[:nb]
                        dw.write(w_now)
                        await dw.drain()
                        log(f"CUT conn={cid} topic={topic} pkt={len(pkt)} sent={nb}")
                        await asyncio.sleep(pause)
                        dw.close()
                        w.close()
                        return
                out += pkt
            if out:
                dw.write(out)
                await dw.drain()
    except OSError as e:
        log(f"down err {e}")
    dw.close()


async def handle(dr, dw):
    state["n"] += 1
    cid = state["n"]
    try:
        ur, uw = await asyncio.open_connection(UH, UP)
    except OSError as e:
        log(f"upstream fail {e}")
        dw.close()
        return
    log(f"OPEN conn={cid}")
    conns[dw] = ""
    await asyncio.gather(pump_up(dr, uw, dw), pump_down(ur, uw, dw, cid))
    conns.pop(dw, None)
    log(f"CLOSE conn={cid}")


async def ctrl(r, w):
    line = (await r.readline()).decode().split()
    if line and line[0] == "cut":
        state["armed"] = (line[1], int(line[2]), float(line[3]))
        log(f"ARM {state['armed']}")
    elif line and line[0] == "drop":
        pre = line[1] if len(line) > 1 else ""
        hit = [c for c, cid in list(conns.items()) if cid.startswith(pre)]
        for c in hit:
            c.close()
        log(f"DROP {pre} {len(hit)}")
    w.write(b"ok\n")
    await w.drain()
    w.close()


async def main():
    s = await asyncio.start_server(handle, LH, LP)
    c = await asyncio.start_server(ctrl, "127.0.0.1", CP)
    log("START")
    async with s, c:
        await asyncio.gather(s.serve_forever(), c.serve_forever())


asyncio.run(main())
