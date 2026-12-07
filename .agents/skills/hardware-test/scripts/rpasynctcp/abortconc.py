"""abortconc.py HOST ROUNDS: each round one connection that makes the server abort() inside the recv callback
(TLS ClientHello start on port 80), then 4 concurrent GET / (5 s limit) and 2 /events held 2 s. With the base library the
aborted pcb is freed twice, so the next concurrent pcbs can share memory. Prints per-round result counts."""

from concurrent.futures import ThreadPoolExecutor
import re
import socket
import sys
import time

from abortrecv import TLS_HELLO

host, rounds = sys.argv[1], int(sys.argv[2])


def get(path: str, hold: float) -> str:
    try:
        s = socket.create_connection((host, 80), timeout=3)
    except OSError as e:
        return type(e).__name__
    with s:
        try:
            s.sendall(
                f"GET {path} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n".encode()
            )
            end, got, eof = time.time() + hold, b"", False
            # an idle /events stream sends nothing until its 10 s ping, so the hold deadline ends the read
            while (left := end - time.time()) > 0:
                s.settimeout(left if got else max(left, 3))
                try:
                    d = s.recv(4096)
                except TimeoutError:
                    break
                if not d:
                    eof = True
                    break
                got += d
        except OSError as e:
            return type(e).__name__
    if not got:
        return "noanswer"
    if not got.startswith(b"HTTP/1.1 200"):
        return "bad"
    head, sep, body = got.partition(b"\r\n\r\n")
    clen = re.search(rb"(?im)^content-length:\s*(\d+)", head)
    if not sep or (path == "/" and clen and len(body) != int(clen[1])):
        return "truncated"
    # / is sent with Connection: close and must end with a FIN; /events must stay open for the hold
    if eof != (path == "/"):
        return "stalled" if path == "/" else "closed"
    return "ok"


tot = {}
with ThreadPoolExecutor(8) as ex:
    for r in range(rounds):
        try:
            s = socket.create_connection((host, 80), timeout=3)
        except OSError:
            tot["abortconnfail"] = tot.get("abortconnfail", 0) + 1
        else:
            # how the aborted connection ended: rst is the expected answer to the abort()
            with s:
                try:
                    s.sendall(TLS_HELLO)
                    k = "abort_data" if s.recv(64) else "abort_fin"
                except ConnectionResetError:
                    k = "abort_rst"
                except OSError:
                    k = "abort_noanswer"
            tot[k] = tot.get(k, 0) + 1
        futs = [ex.submit(get, "/", 5.0) for _ in range(4)] + [
            ex.submit(get, "/events", 2.0) for _ in range(2)
        ]
        res = [f.result() for f in futs]
        for x in res:
            tot[x] = tot.get(x, 0) + 1
        print(f"round {r} {res}", flush=True)
        time.sleep(0.5)
print("ABORTCONC", tot, flush=True)
