"""TCP + UDP relay on 127.0.0.1 in front of a device's native OTA port, with fault injection.

Usage: proxy.py --port LPORT --target HOST:PORT [faults] > proxy.log
The client is pointed at 127.0.0.1:LPORT (espota2.run_ota("127.0.0.1", LPORT, ...)); it sends its UDP data
phase to the TCP peer address, so UDP passes through the same port here. Device replies are never dropped.
Faults:
  --hold-first-reply S   hold the device's first TCP reply S seconds (client then picks UDP above 0.75 s);
                         only on connection 1 unless --hold-all
  --drop-large N         drop client-to-device datagrams larger than N bytes
  --close-conn K[,K]     close the K-th TCP connection (1-based) right after accept
  --reset-at BYTES       once: after BYTES client-to-device TCP bytes on one connection, reset both sides
Every event and a COUNTERS line per connection go to stdout with timestamps; SIGTERM prints TOTALS."""

import argparse
import contextlib
import signal
import socket
import struct
import sys
import threading
import time

p = argparse.ArgumentParser(allow_abbrev=False)
p.add_argument("--port", type=int, required=True)
p.add_argument("--target", required=True)
p.add_argument("--hold-first-reply", type=float, default=0.0)
p.add_argument("--hold-all", action="store_true")
p.add_argument("--drop-large", type=int, default=0)
p.add_argument("--close-conn", default="")
p.add_argument("--reset-at", type=int, default=0)
a = p.parse_args()
TH, TP = a.target.rsplit(":", 1)
TARGET = (TH, int(TP))
CLOSE = {int(x) for x in a.close_conn.split(",") if x}
T0 = time.time()
lock = threading.Lock()
tot = {
    "conns": 0,
    "closed_early": 0,
    "held": 0,
    "resets": 0,
    "udp_c2d": 0,
    "udp_c2d_bytes": 0,
    "udp_dropped": 0,
    "udp_d2c": 0,
    "udp_d2c_err": 0,
    "udp_send_err": 0,
}
tot_lock = threading.Lock()
states: dict[int, dict] = {}


def count(k: str, n: int = 1) -> int:
    with tot_lock:
        tot[k] += n
        return tot[k]


def take_reset() -> bool:
    # One reset per run: the check and the increment are one step.
    with tot_lock:
        if tot["resets"]:
            return False
        tot["resets"] = 1
        return True


def log(m: str) -> None:
    with lock:
        print(f"{time.strftime('%H:%M:%S')} {time.time() - T0:8.2f} {m}", flush=True)


def rst(s: socket.socket) -> None:
    # SO_LINGER 0 makes the close send RST. close() alone does not end a recv() blocked in the
    # other thread (it keeps the socket open, so nothing is sent); SHUT_RD wakes it without a FIN.
    if s.fileno() == -1:  # already reset by the other pump
        return
    try:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    except OSError as e:
        log(f"SO_LINGER failed, close sends FIN not RST: {e}")
    with contextlib.suppress(OSError):
        s.shutdown(socket.SHUT_RD)
    with contextlib.suppress(OSError):
        s.close()


def handle(n: int, c: socket.socket) -> None:
    if n in CLOSE:
        count("closed_early")
        log(f"tcp#{n} CLOSE right after accept")
        c.close()
        return
    try:
        d = socket.create_connection(TARGET, timeout=10)
    except OSError as e:
        log(f"tcp#{n} upstream connect failed {e}")
        c.close()
        return
    d.settimeout(None)
    st = {"c2d": 0, "d2c": 0, "end": None}
    states[n] = st
    hold = a.hold_first_reply if (a.hold_all or n == 1) else 0.0
    dead = threading.Event()

    def pump(src: socket.socket, dst: socket.socket, key: str) -> None:
        nonlocal hold
        try:
            while not dead.is_set():
                b = src.recv(4096)
                if not b:
                    st["end"] = st["end"] or (
                        "client closed" if key == "c2d" else "device closed"
                    )
                    with contextlib.suppress(OSError):
                        dst.shutdown(socket.SHUT_WR)
                    return
                if key == "d2c" and hold:
                    count("held")
                    log(f"tcp#{n} HOLD device's first reply ({len(b)} B) {hold:.1f}s")
                    time.sleep(hold)
                    hold = 0.0
                dst.sendall(b)
                st[key] += len(b)
                if (
                    key == "c2d"
                    and a.reset_at
                    and st["c2d"] >= a.reset_at
                    and take_reset()
                ):
                    st["end"] = f"RESET both sides at c2d={st['c2d']}"
                    log(f"tcp#{n} {st['end']}")
                    dead.set()
                    rst(c)
                    rst(d)
                    return
        except OSError as e:
            st["end"] = st["end"] or f"{key} err {e}"
            dead.set()
            # Pass the failure on at once; the other pump is blocked in recv() on its socket.
            rst(c)
            rst(d)

    log(f"tcp#{n} open")
    threads = [
        threading.Thread(target=pump, args=(c, d, "c2d"), daemon=True),
        threading.Thread(target=pump, args=(d, c, "d2c"), daemon=True),
    ]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    for s in (c, d):
        with contextlib.suppress(OSError):
            s.close()
    log(f"COUNTERS tcp#{n} c2d={st['c2d']} d2c={st['d2c']} end={st['end']}")


def tcp_server(srv: socket.socket) -> None:
    while True:
        c, _ = srv.accept()
        threading.Thread(target=handle, args=(count("conns"), c), daemon=True).start()


def udp_server(u: socket.socket) -> None:
    ups: dict[tuple, socket.socket] = {}

    def back(client: tuple, up: socket.socket) -> None:
        while True:
            try:
                b = up.recv(4096)
            except ConnectionRefusedError:
                # ICMP port unreachable: the device's UDP socket is not open (yet); keep the flow
                log(f"udp flow {client[1]} device port unreachable")
                continue
            except OSError as e:
                log(f"udp flow {client[1]} reply reader stopped: {e}")
                # The next datagram from this client builds a new flow.
                if ups.get(client) is up:
                    del ups[client]
                up.close()
                return
            try:
                u.sendto(b, client)
            except OSError as e:
                count("udp_d2c_err")
                log(f"udp flow {client[1]} reply to client err {e}")
                continue
            count("udp_d2c")

    while True:
        b, client = u.recvfrom(65535)
        if (up := ups.get(client)) is None:
            try:
                up = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                up.connect(TARGET)
            except OSError as e:
                log(f"udp relay err for flow {client[1]}, datagram lost: {e}")
                continue
            ups[client] = up
            threading.Thread(target=back, args=(client, up), daemon=True).start()
            log(f"udp new client flow {client[1]}")
        if a.drop_large and len(b) > a.drop_large:
            count("udp_dropped")
            continue
        try:
            try:
                up.send(b)
            except ConnectionRefusedError:
                # An ICMP error left by an earlier datagram fails this send once; it was not sent.
                up.send(b)
        except OSError as e:
            count("udp_send_err")
            log(f"udp send err {e}")
            continue
        count("udp_c2d")
        count("udp_c2d_bytes", len(b))


def totals(*_) -> None:
    for n, st in list(states.items()):
        log(f"FINAL tcp#{n} c2d={st['c2d']} d2c={st['d2c']} end={st['end']}")
    with tot_lock:
        line = " ".join(f"{k}={v}" for k, v in tot.items())
    log("TOTALS " + line)
    sys.exit(0)


signal.signal(signal.SIGTERM, totals)
signal.signal(signal.SIGINT, totals)
# Bind both before reporting readiness, so a port still held by another proxy fails startup.
tcp = socket.socket()
tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
try:
    tcp.bind(("127.0.0.1", a.port))
    tcp.listen(4)
    udp.bind(("127.0.0.1", a.port))
except OSError as e:
    log(f"BIND FAILED 127.0.0.1:{a.port} {e}")
    sys.exit(1)
log(
    f"listening 127.0.0.1:{a.port} -> {TARGET} hold={a.hold_first_reply} hold_all={a.hold_all} "
    f"drop_large={a.drop_large} close={sorted(CLOSE)} reset_at={a.reset_at}"
)
servers = [
    threading.Thread(target=udp_server, args=(udp,), daemon=True, name="udp"),
    threading.Thread(target=tcp_server, args=(tcp,), daemon=True, name="tcp"),
]
for t in servers:
    t.start()
while True:
    time.sleep(1)
    for t in servers:
        if not t.is_alive():
            log(f"FATAL {t.name} server thread died")
            sys.exit(1)
