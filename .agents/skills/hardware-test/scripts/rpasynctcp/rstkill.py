"""rstkill.py HOST N [PATH]: N connections closed with a TCP RST (SO_LINGER {1,0}).

Alternates three modes: mid-request (partial request line, then RST), mid-response (full GET, read the first
bytes of the answer, RST) and after-connect (RST right after the handshake). Prints per-mode counts and how many
connections failed to open (a device that stopped answering shows up there)."""

import socket
import struct
import sys
import time

MODES = ("midreq", "midresp", "connect")


def rst_once(host: str, path: str, mode: str) -> bool:
    """Open one connection to port 80 and close it with a RST in MODE; False when it did not open."""
    try:
        s = socket.create_connection((host, 80), timeout=3)
    except OSError as e:
        print(f"{mode} {path} connect failed: {e}", flush=True)
        return False
    s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    try:
        if mode == "midreq":
            s.sendall(f"GET {path} HTTP/1.1\r\nHost: {host}\r\nUser-Ag".encode())
            time.sleep(0.05)
        elif mode == "midresp":
            s.sendall(
                f"GET {path} HTTP/1.1\r\nHost: {host}\r\nAccept-Encoding: gzip\r\n\r\n".encode()
            )
            s.recv(256)
    except OSError as e:
        print(f"{mode} {path} io error: {e}", flush=True)
    s.close()
    return True


def main() -> None:
    host, n = sys.argv[1], int(sys.argv[2])
    path = sys.argv[3] if len(sys.argv) > 3 else "/"
    stats = {m: [0, 0] for m in MODES}  # done, open failures
    for i in range(n):
        m = MODES[i % len(MODES)]
        if rst_once(host, path, m):
            stats[m][0] += 1
            time.sleep(0.2)
        else:
            stats[m][1] += 1
            time.sleep(1)
    print(
        "RSTKILL",
        " ".join(f"{m}={d} openfail={f}" for m, (d, f) in stats.items()),
        flush=True,
    )


if __name__ == "__main__":
    main()
