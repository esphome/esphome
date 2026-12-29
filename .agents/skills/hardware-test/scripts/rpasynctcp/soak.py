"""soak.py HOST SECONDS: hold one /events client for SECONDS (reconnecting if it drops) while every 60 s a burst of
5 RST-closed connections hits / and 2 hit /events. Prints stream stats (bytes, events, drops, longest gap)."""

import socket
import sys
import threading
import time

from rstkill import rst_once

host, secs = sys.argv[1], int(sys.argv[2])
end = time.time() + secs
st = {"bytes": 0, "events": 0, "drops": 0, "maxgap": 0.0}
st |= {"rst": 0, "rstnoanswer": 0, "rstopenfail": 0}


def sse() -> None:
    # last moves only on data, so an outage over several reconnects is one gap
    last = time.time()
    while time.time() < end:
        try:
            # well above the device's 10 s ping, so a quiet healthy stream is not a drop
            with socket.create_connection((host, 80), timeout=25) as s:
                s.sendall(
                    f"GET /events HTTP/1.1\r\nHost: {host}\r\nAccept: text/event-stream\r\n\r\n".encode()
                )
                tail = b""
                while time.time() < end:
                    d = s.recv(4096)
                    if not d:
                        raise OSError("closed by device")
                    now = time.time()
                    st["maxgap"] = max(st["maxgap"], now - last)
                    last = now
                    st["bytes"] += len(d)
                    # each SSE frame has one "event: " field; keep a tail for a marker split across reads
                    buf = tail + d
                    st["events"] += buf.count(b"event: ") - tail.count(b"event: ")
                    tail = buf[-6:]
        except OSError as e:
            # a stall in the last 25 s ends after the run; still count its gap and a timeout as a drop
            st["maxgap"] = max(st["maxgap"], time.time() - last)
            if time.time() >= end and not isinstance(e, TimeoutError):
                break
            st["drops"] += 1
            print(f"{time.strftime('%T')} sse drop: {e}", flush=True)
            time.sleep(1)


t = threading.Thread(target=sse, daemon=True)
t.start()
while time.time() < end:
    time.sleep(min(60, max(0, end - time.time())))
    if time.time() >= end:
        break
    for path, mode in (
        [("/", "midreq"), ("/", "midresp")] * 2
        + [("/", "midreq")]
        + [("/events", "midresp")] * 2
    ):
        res = rst_once(host, path, mode)
        st["rst" if res == "done" else f"rst{res}"] += 1
        time.sleep(0.2)
    print(f"{time.strftime('%T')} {st}", flush=True)
t.join(30)
print("SOAK", st, flush=True)
