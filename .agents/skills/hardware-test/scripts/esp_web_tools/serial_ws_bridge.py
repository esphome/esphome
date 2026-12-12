"""WebSocket <-> serial bridge for the fake navigator.serial in fake_web_serial.js.

Usage: serial_ws_bridge.py PORT [--ws-port 8765] [--log FILE] [--raw FILE]

The serial port is opened once (DTR and RTS low before open, so a native USB
ESP chip is reset at most once) and kept open; the page's open()/close() only
attach and detach. Text frames are JSON control messages, each answered with
{"ack": op}: open {baud}, close, signals {dtr, rts, brk}, reset (RTS pulse,
bridge-only helper), mark {text}; {"error": ...} when the port is missing or the op
unknown. Binary frames are data in both directions.
The log has timestamps and Improv frame summaries only (no payloads), so
Wi-Fi credentials never land in it. --raw keeps every device byte (local only).
"""

import argparse
import asyncio
import contextlib
import json
import pathlib
import re
import threading
import time

import serial
import websockets

ANSI = re.compile(rb"\x1b\[[0-9;]*m")
IMPROV_TYPES = {1: "STATE", 2: "ERROR", 3: "RPC", 4: "RPC_RESULT"}


def improv_frames(buf: bytes) -> tuple[list[str], bytes]:
    """Return the complete frames and the bytes to carry into the next read."""
    out = []
    i = buf.find(b"IMPROV")
    while i >= 0:
        if i + 9 > len(buf) or i + 9 + buf[i + 8] > len(buf):
            return out, buf[i:]
        typ, ln = buf[i + 7], buf[i + 8]
        data = buf[i + 9 : i + 9 + ln]
        desc = IMPROV_TYPES.get(typ, str(typ))
        if typ in (1, 2) and data:
            desc += f" {data[0]}"
        elif typ in (3, 4) and data:
            desc += f" cmd={data[0]} len={ln}"
        out.append(desc)
        i = buf.find(b"IMPROV", i + 9)
    return out, buf[-5:]


class Bridge:
    def __init__(self, port: str, log, raw) -> None:
        self.port_name = port
        self.log = log
        self.raw = raw
        self.ser: serial.Serial | None = None
        self.attached = False
        self.ws = None
        self.baud = 115200
        self.loop: asyncio.AbstractEventLoop | None = None
        self.t0 = time.monotonic()
        self.tail = b""
        self.itail = b""
        self.watch = None

    def p(self, msg: str) -> None:
        line = f"{time.strftime('%H:%M:%S')} +{time.monotonic() - self.t0:8.3f} {msg}"
        print(line, flush=True)
        if self.log:
            # A full disk must not kill the reader thread.
            with contextlib.suppress(OSError):
                self.log.write(line + "\n")
                self.log.flush()

    def open_serial(self) -> None:
        s = serial.Serial()
        s.port = self.port_name
        s.baudrate = self.baud
        s.timeout = 0.05
        s.dtr = False
        s.rts = False
        s.open()
        self.ser = s
        self.p(f"serial open {self.port_name}")

    def reader(self) -> None:
        while True:
            try:
                if self.ser is None or not self.ser.is_open:
                    self.open_serial()
                data = self.ser.read(4096)
            except (serial.SerialException, OSError) as e:
                self.p(f"serial error {e!r}, reopening")
                with contextlib.suppress(serial.SerialException, OSError):
                    if self.ser:
                        self.ser.close()
                self.ser = None
                time.sleep(0.3)
                continue
            if not data:
                continue
            try:
                self.forward(data)
            except Exception as e:  # noqa: BLE001 -- keep the reader thread alive
                self.p(f"reader error {e!r}")

    def forward(self, data: bytes) -> None:
        if self.attached and self.ws and self.loop:
            asyncio.run_coroutine_threadsafe(self._send(data), self.loop)
        if self.raw:
            self.raw.write(data)
            self.raw.flush()
        frames, self.itail = improv_frames(self.itail + data)
        for f in frames:
            self.p(f"dev> {f}")
        self.tail = (self.tail + data)[-4096:]
        while b"\n" in self.tail:
            line, self.tail = self.tail.split(b"\n", 1)
            t = ANSI.sub(b"", line).decode(errors="replace").strip()
            if self.watch and self.watch.search(t):
                self.p(f"log| {t[:160]}")

    async def _send(self, data: bytes) -> None:
        ws = self.ws
        try:
            await ws.send(data)
        except Exception as e:  # noqa: BLE001 -- the future is never awaited
            self.p(f"dropped {len(data)} device bytes: {e!r}")

    async def handler(self, ws) -> None:
        old, self.ws = self.ws, ws
        if old is not None:
            self.p("ws connected, closing the connection it replaces")
            self.attached = False
            await old.close(1008, "replaced")
        self.p("ws connected")
        try:
            async for msg in ws:
                if isinstance(msg, bytes):
                    for f in improv_frames(msg)[0]:
                        self.p(f"host> {f}")
                    try:
                        self.ser.write(msg)
                    except (serial.SerialException, OSError, AttributeError) as e:
                        self.p(f"write failed {e!r}")
                        await ws.close(1011, "serial write failed")
                        break
                    continue
                try:
                    m = json.loads(msg)
                    op = m["op"]
                except (ValueError, KeyError, TypeError) as e:
                    self.p(f"bad ctl frame {msg[:80]!r}: {e!r}")
                    await ws.send(json.dumps({"error": "bad frame"}))
                    continue
                err = None
                if op in ("open", "signals", "reset") and self.ser is None:
                    err = "serial port not open"
                elif op not in ("open", "close", "signals", "reset", "mark"):
                    err = "unknown op"
                if err:
                    self.p(f"ctl error {err}: {json.dumps(m)}")
                    await ws.send(json.dumps({"error": err, "op": op}))
                    continue
                try:
                    await self.control(op, m)
                except (serial.SerialException, OSError, AttributeError) as e:
                    self.p(f"ctl failed {e!r}: {json.dumps(m)}")
                    await ws.send(json.dumps({"error": str(e), "op": op}))
                    continue
                self.p(f"ctl {json.dumps(m)}")
                await ws.send(json.dumps({"ack": op}))
        finally:
            if self.ws is ws:
                self.attached = False
                self.ws = None
            self.p("ws closed")

    async def control(self, op: str, m: dict) -> None:
        ser = self.ser  # the reader thread may swap it while an op runs
        if op == "open":
            if m.get("baud"):
                self.baud = m["baud"]
                ser.baudrate = self.baud
            ser.reset_input_buffer()
            self.attached = True
        elif op == "close":
            self.attached = False
        elif op == "signals":
            if "dtr" in m:
                ser.dtr = m["dtr"]
            if "rts" in m:
                ser.rts = m["rts"]
            if m.get("brk") is not None:
                ser.break_condition = m["brk"]
        elif op == "reset":
            # The DTR edge makes macOS send the line state with RTS set.
            ser.dtr = True
            ser.rts = False
            await asyncio.sleep(0.1)
            ser.dtr = False
            ser.rts = True
            await asyncio.sleep(0.2)
            ser.rts = False


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("--ws-port", type=int, default=8765)
    ap.add_argument("--log")
    ap.add_argument("--raw")
    ap.add_argument(
        "--watch",
        help="regex of device log lines to copy into the log (never credentials)",
    )
    a = ap.parse_args()
    b = Bridge(
        a.port,
        pathlib.Path(a.log).open("a", encoding="utf-8") if a.log else None,  # noqa: SIM115
        pathlib.Path(a.raw).open("ab") if a.raw else None,  # noqa: SIM115
    )
    b.watch = re.compile(a.watch) if a.watch else None
    b.loop = asyncio.get_running_loop()
    b.open_serial()
    threading.Thread(target=b.reader, daemon=True).start()
    # only pages served from this machine (any browser tab can open a WebSocket to localhost)
    local = re.compile(r"https?://(127\.0\.0\.1|localhost)(:\d+)?")
    async with websockets.serve(
        b.handler, "127.0.0.1", a.ws_port, max_size=None, origins=[local]
    ):
        b.p(f"listening ws://127.0.0.1:{a.ws_port}")
        await asyncio.Future()


if __name__ == "__main__":
    asyncio.run(main())
