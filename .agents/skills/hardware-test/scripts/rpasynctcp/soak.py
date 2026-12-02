"""soak.py HOST SECONDS: hold one /events client for SECONDS (reconnecting if it drops) while every 60 s a burst of
5 RST-closed connections hits / and 2 hit /events. Prints stream stats (bytes, events, drops, longest gap)."""

import socket
import sys
import threading
import time

from rstkill import rst_once

host, secs = sys.argv[1], int(sys.argv[2])
end = time.time() + secs
st = {"bytes": 0, "events": 0, "drops": 0, "maxgap": 0.0, "rst": 0, "rstfail": 0}


def sse() -> None:
    while time.time() < end:
        try:
            s = socket.create_connection((host, 80), timeout=10)
            s.sendall(
                f"GET /events HTTP/1.1\r\nHost: {host}\r\nAccept: text/event-stream\r\n\r\n".encode()
            )
            last = time.time()
            while time.time() < end:
                d = s.recv(4096)
                if not d:
                    raise OSError("closed by device")
                now = time.time()
                st["maxgap"] = max(st["maxgap"], now - last)
                last = now
                st["bytes"] += len(d)
                st["events"] += d.count(b"\n\n")
            s.close()
        except OSError as e:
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
        st["rst" if rst_once(host, path, mode) else "rstfail"] += 1
        time.sleep(0.2)
    print(f"{time.strftime('%T')} {st}", flush=True)
t.join(15)
print("SOAK", st, flush=True)
