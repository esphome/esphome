"""Raw native API keepalive probe (plaintext framing, no client library).

usage: kaclient.py HOST MODE SECONDS [TAG]
MODE idle:  Hello, then answer every device PingRequest; log ping times relative to the last client send.
MODE mute:  Hello, then keep reading but never answer; log pings and when the device closes.
MODE silent: TCP connect and send nothing; log when the device closes.
MODE noisestall: send the Noise client hello frame only; log the server reply and when the device closes.
Every line: wall time, seconds since connect, event. Last line: RESULT ...
"""

import select
import socket
import sys
import time

HOST, MODE, SECS = sys.argv[1], sys.argv[2], float(sys.argv[3])
TAG = sys.argv[4] if len(sys.argv) > 4 else MODE
if MODE not in ("idle", "mute", "silent", "noisestall"):
    sys.exit(__doc__)


def varint(v: int) -> bytes:
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        out.append(b | 0x80 if v else b)
        if not v:
            return bytes(out)


def dvarint(buf: bytes, pos: int) -> tuple[int, int]:
    value = shift = 0
    while True:
        b = buf[pos]
        pos += 1
        value |= (b & 0x7F) << shift
        if not b & 0x80:
            return value, pos
        shift += 7


def fields(payload: bytes) -> dict[int, object]:
    out, pos = {}, 0
    while pos < len(payload):
        key, pos = dvarint(payload, pos)
        f, wt = key >> 3, key & 7
        if wt == 0:
            v, pos = dvarint(payload, pos)
        elif wt == 2:
            ln, pos = dvarint(payload, pos)
            v = payload[pos : pos + ln]
            pos += ln
        else:
            raise ValueError(wt)
        out[f] = v
    return out


def frame(mtype: int, payload: bytes = b"") -> bytes:
    return b"\x00" + varint(len(payload)) + varint(mtype) + payload


class Probe:
    """One TCP connection to the device, with times relative to the connect and to the last client send."""

    def __init__(self) -> None:
        self.sock = socket.create_connection((HOST, 6053), timeout=10)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.setblocking(False)
        self.t0 = self.last_send = time.monotonic()

    def log(self, msg: str) -> None:
        now = time.monotonic()
        print(
            f"{time.strftime('%H:%M:%S')} t={now - self.t0:7.1f} since_send={now - self.last_send:7.1f} [{TAG}] {msg}",
            flush=True,
        )

    def send(self, data: bytes) -> None:
        self.sock.sendall(data)
        self.last_send = time.monotonic()


def main() -> None:
    pr = Probe()
    pr.log("connected")
    if MODE in ("idle", "mute"):
        hello = b"\x0a" + varint(len(b"kaprobe")) + b"kaprobe" + b"\x10\x01\x18\x0a"
        pr.send(frame(1, hello))
    elif MODE == "noisestall":
        pr.send(b"\x01\x00\x00")
    buf = b""
    pings = []
    closed_at = None
    bad = False
    end = pr.t0 + SECS
    while closed_at is None and not bad and time.monotonic() < end:
        r, _, _ = select.select([pr.sock], [], [], 0.5)
        if not r:
            continue
        try:
            data = pr.sock.recv(4096)
        except OSError as e:
            closed_at = time.monotonic()
            pr.log(f"CLOSED by device ({e.__class__.__name__})")
            break
        if not data:
            closed_at = time.monotonic()
            pr.log("CLOSED by device (EOF)")
            break
        if MODE == "noisestall":
            pr.log(f"noise bytes {data[:24].hex()}")
            if not buf and data[0] != 1:  # a plaintext device rejects with indicator 0
                pr.log("PROTOCOL_MISMATCH: first reply is not a Noise frame")
                bad = True
            buf = buf or data[:1]
            continue
        buf += data
        while len(buf) >= 3:
            if buf[0] != 0:
                pr.log(f"unexpected indicator {buf[0]}")
                bad = True
                break
            try:
                ln, p = dvarint(buf, 1)
                mt, p = dvarint(buf, p)
            except IndexError:
                break
            if len(buf) < p + ln:
                break
            payload, buf = buf[p : p + ln], buf[p + ln :]
            if mt == 2:
                f = fields(payload)
                pr.log(
                    f"HelloResponse name={f.get(4)!r} keepalive_interval(field5)={f.get(5, 'absent')}"
                )
            elif mt == 7:
                pings.append(time.monotonic())
                pr.log(f"PingRequest #{len(pings)}")
                if MODE == "idle":
                    try:
                        pr.send(frame(8))
                    except OSError as e:
                        closed_at = time.monotonic()
                        pr.log(
                            f"CLOSED by device ({e.__class__.__name__} on ping reply)"
                        )
                        break
            elif mt == 5:
                pr.log("DisconnectRequest")
            else:
                pr.log(f"msg type {mt} len {ln}")
    if closed_at is None and not bad:
        pr.log("still open at deadline")
    deltas = [round(b - a, 1) for a, b in zip([pr.t0, *pings], pings, strict=False)]
    closed = f"{closed_at - pr.t0:.1f}" if closed_at else "no"
    print(
        f"RESULT tag={TAG} mode={MODE} pings={len(pings)} ping_gaps={deltas} closed={closed}"
        + (" FRAMING_ERROR" if bad else ""),
        flush=True,
    )
    if bad:
        sys.exit(1)


if __name__ == "__main__":
    main()
