"""rstkill.py HOST N [PATH]: N connections closed with a TCP RST (SO_LINGER {1,0}).

Alternates three modes: mid-request (partial request line, then RST), mid-response (full GET, read the first
bytes of the answer, RST) and after-connect (RST right after the handshake). Prints per-mode counts and how many
connections failed to open (a device that stopped answering shows up there)."""

import socket
import struct
import sys
import time

MODES = ("midreq", "midresp", "connect")


def rst_once(host: str, path: str, mode: str) -> str:
    """Open one connection to port 80 and close it with a RST in MODE.

    Returns "done", "openfail", or "noanswer" when midresp got no reply (timeout, FIN or an I/O error)."""
    try:
        s = socket.create_connection((host, 80), timeout=3)
    except OSError as e:
        print(f"{mode} {path} connect failed: {e}", flush=True)
        return "openfail"
    s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    res = "done"
    try:
        if mode == "midreq":
            s.sendall(f"GET {path} HTTP/1.1\r\nHost: {host}\r\nUser-Ag".encode())
            time.sleep(0.05)
        elif mode == "midresp":
            s.sendall(
                f"GET {path} HTTP/1.1\r\nHost: {host}\r\nAccept-Encoding: gzip\r\n\r\n".encode()
            )
            if not s.recv(256):
                res = "noanswer"
    except OSError as e:
        print(f"{mode} {path} io error: {e}", flush=True)
        res = "noanswer"
    s.close()
    return res


def main() -> None:
    host, n = sys.argv[1], int(sys.argv[2])
    path = sys.argv[3] if len(sys.argv) > 3 else "/"
    stats = {m: {"done": 0, "noanswer": 0, "openfail": 0} for m in MODES}
    for i in range(n):
        m = MODES[i % len(MODES)]
        res = rst_once(host, path, m)
        stats[m][res] += 1
        time.sleep(1 if res == "openfail" else 0.2)
    print(
        "RSTKILL",
        " ".join(
            f"{m}={c['done']} noanswer={c['noanswer']} openfail={c['openfail']}"
            for m, c in stats.items()
        ),
        flush=True,
    )


if __name__ == "__main__":
    main()
