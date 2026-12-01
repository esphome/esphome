"""Idle-then-write check for /events: open K streams, burst a few toggles, stay idle IDLE s, toggle once.

usage: idlewrite.py HOST --idles 30,60,120 --reps 3 [--streams 3] [--json OUT]
Pass per stream and trial: the stream is open through the idle, the post-idle Relay state arrives, and a second
toggle 5 s later also arrives (so the stream survived the first write after the idle). A stream that receives
anything during the idle fails the trial: the idle was not quiet (see idle2-common.yaml for the ping patch).
"""

import argparse
import http.client
import json
import pathlib
import socket
import threading
import time

ap = argparse.ArgumentParser()
ap.add_argument("host")
ap.add_argument("--idles", default="30,60,120")
ap.add_argument("--reps", type=int, default=3)
ap.add_argument("--streams", type=int, default=3)
ap.add_argument("--burst", type=int, default=6)
ap.add_argument("--json")
ap.add_argument("--busy", type=float, default=0)
args = ap.parse_args()
H = args.host
T0 = time.monotonic()


def now():
    return time.monotonic() - T0


def post(path):
    try:
        c = http.client.HTTPConnection(H, 80, timeout=5)
        c.request("POST", path, body=b"", headers={"Content-Length": "0"})
        r = c.getresponse()
        r.read()
        c.close()
        return r.status
    except Exception as e:  # noqa: BLE001
        return repr(e)


def toggle():
    try:
        c = http.client.HTTPConnection(H, 80, timeout=5)
        c.request(
            "POST", "/switch/Relay/toggle", body=b"", headers={"Content-Length": "0"}
        )
        r = c.getresponse()
        r.read()
        c.close()
        return r.status
    except Exception as e:  # noqa: BLE001
        return repr(e)


class Stream(threading.Thread):
    def __init__(self, idx):
        super().__init__(daemon=True)
        self.idx = idx
        self.relay = []  # (t, value)
        self.eof = None
        self.err = None
        self.head = False
        self.bytes = 0
        self.last_rx = None
        self.buf = b""
        self.stop = False

    def run(self):
        try:
            s = socket.create_connection((H, 80), timeout=10)
            s.sendall(
                b"GET /events HTTP/1.1\r\nHost: %s\r\nAccept: text/event-stream\r\n\r\n"
                % H.encode()
            )
            s.settimeout(1.0)
            while not self.stop:
                try:
                    d = s.recv(4096)
                except TimeoutError:
                    continue
                if not d:
                    self.eof = now()
                    break
                self.bytes += len(d)
                self.last_rx = now()
                self.buf += d
                if not self.head:
                    if b"\r\n\r\n" not in self.buf:
                        continue
                    self.head = True
                    self.buf = self.buf.split(b"\r\n\r\n", 1)[1]
                # scan data lines for Relay state
                while b"\n" in self.buf:
                    line, self.buf = self.buf.split(b"\n", 1)
                    line = line.strip()
                    if (
                        line.startswith(b"data:")
                        and b"switch" in line
                        and b"Relay" in line
                        or (line.startswith(b"data:") and b'"switch-relay"' in line)
                    ):
                        try:
                            j = json.loads(line[5:].strip())
                            self.relay.append((now(), j.get("value", j.get("state"))))
                        except (ValueError, AttributeError):
                            pass  # a malformed line must not count as a received state
            s.close()
        except Exception as e:  # noqa: BLE001
            self.err = repr(e)
            self.eof = self.eof or now()


def wait_relay(streams, after, timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if all(
            any(t >= after for t, _ in st.relay) or st.eof is not None for st in streams
        ):
            break
        time.sleep(0.05)
    return [
        next((t - after for t, _ in st.relay if t >= after), None) for st in streams
    ]


results = []
for rep in range(args.reps):
    for idle in [int(x) for x in args.idles.split(",")]:
        streams = [Stream(i) for i in range(args.streams)]
        for st in streams:
            st.start()
            time.sleep(0.3)
        time.sleep(6)  # greeting
        if args.busy:
            post("/switch/Busy/turn_on")
            time.sleep(args.busy)
            post("/switch/Busy/turn_off")
        else:
            for _ in range(args.burst):
                toggle()
                time.sleep(0.15)
        time.sleep(2)
        t_idle = now()
        last_rx_before = [st.last_rx for st in streams]
        time.sleep(idle)
        rx_in_idle = [st.last_rx is not None and st.last_rx > t_idle for st in streams]
        open_after_idle = [st.eof is None for st in streams]
        t1 = now()
        s1 = toggle()
        lat1 = wait_relay(streams, t1, 5)
        time.sleep(5)
        t2 = now()
        s2 = toggle()
        lat2 = wait_relay(streams, t2, 5)
        time.sleep(2)
        r = {
            "rep": rep,
            "idle": idle,
            "post1": s1,
            "post2": s2,
            "streams": [
                {
                    "head": st.head,
                    "rx_in_idle": rx_in_idle[i],
                    "open_after_idle": open_after_idle[i],
                    "lat1": lat1[i],
                    "lat2": lat2[i],
                    "eof": None if st.eof is None else round(st.eof - t1, 2),
                    "err": st.err,
                    "ok": st.head
                    and not rx_in_idle[i]
                    and open_after_idle[i]
                    and lat1[i] is not None
                    and lat2[i] is not None
                    and st.eof is None,
                }
                for i, st in enumerate(streams)
            ],
        }
        for st in streams:
            st.stop = True
        ok = sum(s["ok"] for s in r["streams"])
        print(
            f"[{now():7.1f}] rep {rep} idle {idle}s: {ok}/{len(streams)} ok; "
            + "; ".join(
                f"s{i} head={s['head']} rxidle={s['rx_in_idle']} open={s['open_after_idle']} "
                f"lat1={None if s['lat1'] is None else round(s['lat1'], 2)} "
                f"lat2={None if s['lat2'] is None else round(s['lat2'], 2)} eof={s['eof']} err={s['err']}"
                for i, s in enumerate(r["streams"])
            ),
            flush=True,
        )
        results.append(r)
        time.sleep(3)

tot = sum(len(r["streams"]) for r in results)
ok = sum(s["ok"] for r in results for s in r["streams"])
noisy = sum(s["rx_in_idle"] for r in results for s in r["streams"])
print(
    f"TOTAL {ok}/{tot} stream-trials ok; {noisy} had traffic in the idle window (not a quiet stream: invalid)"
)
if args.json:
    with pathlib.Path(args.json).open("w", encoding="utf-8") as f:
        json.dump(results, f, indent=1)
