"""abortconc.py HOST ROUNDS: each round one connection that makes the server abort() inside the recv callback
(TLS ClientHello start on port 80), then 4 concurrent GET / and 2 /events held 2 s. With the base library the
aborted pcb is freed twice, so the next concurrent pcbs can share memory. Prints per-round result counts."""

from concurrent.futures import ThreadPoolExecutor
import contextlib
import socket
import sys
import time

from abortrecv import TLS_HELLO

host, rounds = sys.argv[1], int(sys.argv[2])


def get(path: str, hold: float) -> str:
    try:
        s = socket.create_connection((host, 80), timeout=3)
        s.sendall(
            f"GET {path} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n".encode()
        )
        end, got = time.time() + hold, b""
        while time.time() < end:
            d = s.recv(4096)
            if not d:
                break
            got += d
        s.close()
        return "ok" if got.startswith(b"HTTP/1.1 200") else "bad"
    except OSError as e:
        return type(e).__name__


tot = {}
with ThreadPoolExecutor(8) as ex:
    for r in range(rounds):
        try:
            s = socket.create_connection((host, 80), timeout=3)
            s.sendall(TLS_HELLO)
            with contextlib.suppress(OSError):
                s.recv(64)
            s.close()
        except OSError:
            tot["abortconnfail"] = tot.get("abortconnfail", 0) + 1
        futs = [ex.submit(get, "/", 2.0) for _ in range(4)] + [
            ex.submit(get, "/events", 2.0) for _ in range(2)
        ]
        res = [f.result() for f in futs]
        for x in res:
            tot[x] = tot.get(x, 0) + 1
        print(f"round {r} {res}", flush=True)
        time.sleep(0.5)
print("ABORTCONC", tot, flush=True)
