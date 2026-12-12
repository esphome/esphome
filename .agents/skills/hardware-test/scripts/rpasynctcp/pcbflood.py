"""pcbflood.py HOST ROUNDS [CONC]: per round open CONC connections at once (more than lwIP's pcb pool) so the
device must kill old pcbs (tcp_kill_*, which frees the pcb before the error callback runs). Odd sockets send a
partial request, even ones hold /events; after 2 s half of each kind close with RST and half with FIN. Prints per-round counts, including how many connections
the device had reset, closed or left open by then."""

import contextlib
import socket
import struct
import sys
import time

host, rounds = sys.argv[1], int(sys.argv[2])
conc = int(sys.argv[3]) if len(sys.argv) > 3 else 24
tot_ok = tot_fail = 0
for r in range(rounds):
    socks, fail = [], 0
    for i in range(conc):
        try:
            s = socket.create_connection((host, 80), timeout=2)
            req = (
                f"GET /events HTTP/1.1\r\nHost: {host}\r\n\r\n"
                if i % 2 == 0
                else f"GET / HTTP/1.1\r\nHost: {host}\r\nX-Pa"
            )
            s.sendall(req.encode())
            socks.append((i, s))
        except OSError:
            fail += 1
    time.sleep(2)
    seen = {"reset": 0, "closed": 0, "silent": 0}
    for i, s in socks:
        # drain every socket (unread data makes Linux close with RST) and note what the device did with it
        s.setblocking(False)
        try:
            while s.recv(4096):
                pass
            seen["closed"] += 1
        except BlockingIOError:
            seen["silent"] += 1
        except OSError:
            seen["reset"] += 1
        if (i // 2) % 2 == 0:
            with contextlib.suppress(OSError):
                s.setsockopt(
                    socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0)
                )
        with contextlib.suppress(OSError):
            s.close()
    tot_ok += len(socks)
    tot_fail += fail
    print(
        f"round {r} opened={len(socks)} failed={fail} device_reset={seen['reset']} "
        f"device_closed={seen['closed']} still_open={seen['silent']}",
        flush=True,
    )
    time.sleep(1)
print(f"PCBFLOOD rounds={rounds} opened={tot_ok} failed={tot_fail}", flush=True)
