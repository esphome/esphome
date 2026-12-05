"""Driver for the bluetooth_proxy 0x3e fallback: aioesphomeapi against the proxy plus the blref dongle's command port.

drive.py HOST OUT STEP [args]
  normal NAME N        N cold connect/discover/disconnect cycles (V3 without cache, cache cleared each time)
  fallback             dongle refuse -> connect, accept -> connect, refuse twice -> MEDIUM, accept -> FAST again
  table                identities 1..5 refused in turn, then each accepted; then remove/add order check
  drop                 refuse, accept with a drop during discovery, accept; then a client close during discovery
  third N A,B,C        two held (cached) links plus a third cold connect, rotating over the three named peers
Peers are found by their advertised name (the dongle is blref-<identity>). Env API_KEY, DONGLE_CMD (the dongle's
command port), FB_START (first fallback phase), DROPMS, BUDGET (seconds for a cold connect plus discovery). JSON lines
to OUT, the device log (DEBUG) to OUT.log. fallback and table expect an empty fallback table: reboot the proxy before a
fresh run (an FB_START resume keeps it).
"""

import asyncio
import json
import os
import pathlib
import re
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from aioesphomeapi import LogLevel  # noqa: E402
from apiconn import adv_name, connect, log_text  # noqa: E402
import serial  # noqa: E402

OPEN = re.compile(r"Connection open(?! error| failed)")
BUDGET = float(os.environ.get("BUDGET", "60"))
# device log lines kept with each attempt
MARK_KEYS = (
    "IVLOG",
    "reason=",
    "elaxed",
    "Remote closed",
    "status=",
    "conn params",
    "discovery complete",
    "next attempt uses",
)


async def api_lost(expected: bool) -> None:
    """on_stop for connect(): a dropped API session ends the run, so later attempts are not recorded as no_advert."""
    if not expected:
        print(
            "API session to the proxy ended unexpectedly", file=sys.stderr, flush=True
        )
        os._exit(1)


class Drv:
    def __init__(self, cli, out: str) -> None:
        self.cli = cli
        self.out = pathlib.Path(out).open("a", encoding="utf-8")  # noqa: SIM115
        self.log = pathlib.Path(out + ".log").open("a", encoding="utf-8")  # noqa: SIM115
        self.peers: dict[str, tuple[int, int, float]] = {}
        self.marks: list[str] = []
        self.conns: dict[int, dict] = {}
        self.hold = False
        port = os.environ.get("DONGLE_CMD")
        self.dongle = serial.Serial(port, 115200, timeout=0.2) if port else None

    def rec(self, **kw) -> None:
        kw["ts"] = round(time.time(), 3)
        self.out.write(json.dumps(kw) + "\n")
        self.out.flush()
        print(json.dumps(kw), flush=True)

    def cmd(self, *cmds: str) -> None:
        if self.dongle is None:
            sys.exit("DONGLE_CMD is not set")
        for c in cmds:
            self.dongle.write((c + "\n").encode())
            self.log.write(f"{time.time():.3f} DONGLE {c}\n")
        self.dongle.flush()

    def on_log(self, msg) -> None:
        t = log_text(msg)
        self.log.write(f"{time.time():.3f} {t}\n")
        self.log.flush()
        self.marks.append(t)

    async def start(self) -> None:
        info = await self.cli.device_info()
        self.flags = info.bluetooth_proxy_feature_flags_compat(self.cli.api_version)
        self.cli.subscribe_logs(self.on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)

        def on_adv(m) -> None:
            for a in m.advertisements:
                n = adv_name(bytes(a.data))
                if n:
                    self.peers[n] = (a.address, a.address_type, time.monotonic())

        self.unsub = self.cli.subscribe_bluetooth_le_raw_advertisements(on_adv)

    async def wait_adv(
        self, name: str, fresh: float = 3.0, timeout: float = 60
    ) -> bool:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            p = self.peers.get(name)
            if p and time.monotonic() - p[2] < fresh:
                return True
            await asyncio.sleep(0.2)
        return False

    async def clear(self, name: str) -> bool:
        for _ in range(4):
            try:
                r = await self.cli.bluetooth_device_clear_cache(self.peers[name][0])
                if r.success:
                    return True
                print(f"clear cache failed: error={r.error}", flush=True)
            except Exception as e:  # noqa: BLE001
                print(f"clear cache error: {e}", flush=True)
            await asyncio.sleep(2)
        return False

    async def attempt(
        self,
        name: str,
        cache: bool = False,
        discover: bool = True,
        timeout: float | None = None,
        close_on_open: bool = False,
    ) -> dict:
        """One connect (+ services when not cached); disconnects at the end unless held.

        close_on_open disconnects as soon as the proxy logs the link up, before discovery finishes."""
        if not await self.wait_adv(name):
            return {"name": name, "result": "no_advert"}
        if not cache and not await self.clear(name):
            return {"name": name, "result": "clear_failed"}
        addr, atype, _ = self.peers[name]
        # a V3 connect without cache answers only after discovery, so it gets the whole budget
        if timeout is None:
            timeout = 20 if cache else BUDGET
        st = {"first": None, "lost": []}

        def on_state(c: bool, mtu: int, err: int) -> None:
            if st["first"] is None:
                st["first"] = (c, mtu, err, time.monotonic())
            elif not c:
                st["lost"].append((err, time.monotonic()))

        self.marks = []
        t0 = time.monotonic()
        res: dict = {"name": name}
        task = asyncio.ensure_future(
            self.cli.bluetooth_device_connect(
                addr,
                on_state,
                timeout=timeout,
                feature_flags=self.flags,
                has_cache=cache,
                address_type=atype,
            )
        )
        if close_on_open:
            while not task.done() and not any(OPEN.search(m) for m in self.marks):
                await asyncio.sleep(0.02)
            res["closed_early"] = not task.done() and st["first"] is None
            res["t_close"] = round(time.monotonic() - t0, 3)
            try:
                await asyncio.wait_for(self.cli.bluetooth_device_disconnect(addr), 15)
            except Exception as e:  # noqa: BLE001
                res["close_exc"] = f"{type(e).__name__}: {e}"
                # unknown: the close may not have reached the proxy
                res["closed_early"] = None
        try:
            st["cancel"] = await task
        except Exception as e:  # noqa: BLE001
            res["exc"] = f"{type(e).__name__}: {e}"
        # a connected response means discovery finished before the close landed
        if res.get("closed_early") and st["first"] is not None and st["first"][0]:
            res["closed_early"] = False
        if st["first"] is not None:
            c, mtu, err, t1 = st["first"]
            res.update(connected=c, err=err, t_conn=round(t1 - t0, 3))
        else:
            res["connected"] = False
        if res["connected"] and discover and not cache:
            try:
                svcs = await asyncio.wait_for(
                    self.cli.bluetooth_gatt_get_services(addr),
                    max(BUDGET - (time.monotonic() - t0), 1),
                )
                res["t_svc"] = round(time.monotonic() - t0, 3)
                res["n_svc"] = len(svcs.services)
                res["n_chr"] = sum(len(s.characteristics) for s in svcs.services)
            except Exception as e:  # noqa: BLE001
                res["svc_exc"] = f"{type(e).__name__}: {e}"
                res["t_fail"] = round(time.monotonic() - t0, 3)
        await asyncio.sleep(0.3)
        res["lost"] = [(e, round(t - t0, 3)) for e, t in st["lost"]]
        res["marks"] = [m for m in self.marks if any(k in m for k in MARK_KEYS)][-12:]
        if res["connected"] and not close_on_open:
            self.conns[addr] = st
            if not self.hold and (err := await self.disconnect(name)):
                res["disc_exc"] = err
        elif st.get("cancel"):
            st["cancel"]()
        return res

    async def disconnect(self, name: str) -> str | None:
        """Returns the error of a failed disconnect, so the record shows the link may still be up."""
        addr = self.peers[name][0]
        st = self.conns.pop(addr, None)
        err = None
        try:
            await asyncio.wait_for(self.cli.bluetooth_device_disconnect(addr), 15)
        except Exception as e:  # noqa: BLE001
            err = f"{type(e).__name__}: {e}"
            print(f"disconnect {name}: {err}", flush=True)
        if st and st.get("cancel"):
            st["cancel"]()
        await asyncio.sleep(1.5)
        return err


async def main() -> None:
    host, out, step = sys.argv[1], sys.argv[2], sys.argv[3]
    cli = await connect(host, on_stop=api_lost)
    d = Drv(cli, out)
    await d.start()
    await asyncio.sleep(3)
    if step == "normal":
        name, n = sys.argv[4], int(sys.argv[5])
        for i in range(n):
            d.rec(step=step, i=i, **await d.attempt(name))
            await asyncio.sleep(3)
    elif step == "fallback":
        dev = "blref-1"
        d.cmd("D0", "I1", "A")
        await asyncio.sleep(2)
        fb_start = int(os.environ.get("FB_START", "0"))
        if fb_start == 0:
            d.rec(step=step, phase="0_accept_baseline", **await d.attempt(dev))
        for phase, mode in (
            ("1_refuse_strike", "R"),
            ("2_accept_clears_strike", "A"),
            ("3_refuse_strike", "R"),
            ("4_refuse_second", "R"),
            ("5_accept_medium", "A"),
            ("6_accept_medium_again", "A"),
            ("7_refuse_at_medium", "R"),
            ("8_accept_fast_again", "A"),
        )[max(fb_start - 1, 0) :]:
            d.cmd(mode)
            await asyncio.sleep(2)
            d.rec(step=step, phase=phase, **await d.attempt(dev, discover=mode == "A"))
            await asyncio.sleep(2)
    elif step == "table":
        d.cmd("D0")

        async def relax(i: int, tag: str) -> None:
            d.cmd(f"I{i}", "R")
            await asyncio.sleep(2)
            for k in (1, 2):
                d.rec(
                    step=step,
                    phase=f"{tag}_refuse_{i}_{k}",
                    **await d.attempt(f"blref-{i}", discover=False),
                )
                await asyncio.sleep(1)

        async def check(i: int, tag: str) -> None:
            d.cmd(f"I{i}", "A")
            await asyncio.sleep(2)
            d.rec(step=step, phase=f"{tag}_check_{i}", **await d.attempt(f"blref-{i}"))

        for i in range(1, 6):
            await relax(i, "fill")
        for i in range(1, 6):
            await check(i, "fill")
        # order after a removal: table is [2,3,4,5]; peer drops 3 during discovery, then relax 1, 0 and 2: 2 then 4
        # must go, leaving [5,1,0,2]; a swap removal ([2,5,4]) would evict 5 instead
        d.cmd("I3", "D1200", "A")
        await asyncio.sleep(2)
        r = await d.attempt("blref-3")
        d.rec(step=step, phase="drop_3", **r)
        if "n_svc" in r:
            sys.exit(
                "drop_3 finished discovery before the drop: lower D or use the large table"
            )
        # the order check below only means something if the proxy really removed entry 3
        if not any("MEDIUM attempt did not finish" in m for m in r.get("marks", [])):
            sys.exit(
                "drop_3 did not remove the entry: lower D, use the large table, or check the drop_3 record"
            )
        d.cmd("D0")
        await relax(1, "order")
        await relax(0, "order")
        await relax(2, "order")
        for i in (2, 3, 4, 5, 1, 0):
            await check(i, "order")
    elif step == "drop":
        dev = "blref-2"
        d.cmd("I2", "D0", "R")
        await asyncio.sleep(2)
        for k in (1, 2):
            d.rec(
                step=step, phase=f"1_refuse_{k}", **await d.attempt(dev, discover=False)
            )
        d.cmd(f"D{os.environ.get('DROPMS', '1200')}", "A")
        await asyncio.sleep(2)
        d.rec(step=step, phase="2_peer_drop_in_discovery", **await d.attempt(dev))
        d.cmd("D0")
        await asyncio.sleep(2)
        d.rec(step=step, phase="3_accept", **await d.attempt(dev))
        # client close during discovery: relax again, then disconnect as soon as the link is up
        d.cmd("R")
        await asyncio.sleep(2)
        for k in (1, 2):
            d.rec(
                step=step, phase=f"4_refuse_{k}", **await d.attempt(dev, discover=False)
            )
        d.cmd("A")
        await asyncio.sleep(2)
        d.rec(
            step=step,
            phase="5_client_close_in_discovery",
            **await d.attempt(dev, close_on_open=True),
        )
        await asyncio.sleep(2)
        d.rec(step=step, phase="6_accept", **await d.attempt(dev))
    elif step == "third":
        n = int(sys.argv[4])
        bench = sys.argv[5].split(",")
        for i in range(n):
            third = bench[i % 3]
            held = [b for b in bench if b != third]
            if third in d.peers and d.peers[third][0] in d.conns:
                if err := await d.disconnect(third):
                    d.rec(step=step, i=i, disc_failed=third, disc_exc=err)
                await asyncio.sleep(3)
            for h in held:
                a = d.peers.get(h, (0,))[0]
                if a in d.conns and not d.conns[a]["lost"]:
                    continue
                if (old := d.conns.pop(a, None)) and old.get("cancel"):
                    old["cancel"]()
                d.hold = True
                for _ in range(5):
                    r = await d.attempt(h, cache=True)
                    if r.get("connected"):
                        break
                    d.rec(step=step, i=i, held_failed=h, **r)
                    await asyncio.sleep(3)
                d.hold = False
            await asyncio.sleep(2)
            r = await d.attempt(third)
            r["held_ok"] = [
                (a := d.peers.get(h, (0,))[0]) in d.conns and not d.conns[a]["lost"]
                for h in held
            ]
            d.rec(step=step, i=i, third=third, **r)
            await asyncio.sleep(3)
        for b in bench:
            if (
                b in d.peers
                and d.peers[b][0] in d.conns
                and (err := await d.disconnect(b))
            ):
                d.rec(step=step, disc_failed=b, disc_exc=err)
    else:
        sys.exit(f"unknown step {step}")
    await cli.disconnect()


if __name__ == "__main__":
    asyncio.run(main())
