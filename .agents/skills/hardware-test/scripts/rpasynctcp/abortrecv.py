"""abortrecv.py HOST N: N connections whose first bytes make ESPAsyncWebServer call abort() from inside the
recv callback: alternately a TLS ClientHello start (0x16) and a request line with a NUL byte. Counts how the
device answered (RST / FIN / no answer) and connect failures, so a device that died shows up."""

import socket
import sys
import time

TLS_HELLO = b"\x16\x03\x01\x00\xa5\x01\x00\x00\xa1\x03\x03"


def main() -> None:
    host, n = sys.argv[1], int(sys.argv[2])
    c = {"rst": 0, "fin": 0, "data": 0, "noanswer": 0, "connfail": 0}
    for i in range(n):
        try:
            s = socket.create_connection((host, 80), timeout=3)
        except OSError as e:
            c["connfail"] += 1
            print(f"{i} connect failed: {e}", flush=True)
            time.sleep(2)
            continue
        payload = TLS_HELLO if i % 2 == 0 else b"GET /\x00 HTTP/1.1\r\n"
        try:
            s.sendall(payload)
            d = s.recv(256)
            c["data" if d else "fin"] += 1
        except ConnectionResetError:
            c["rst"] += 1
        except OSError:
            c["noanswer"] += 1
        s.close()
        time.sleep(0.3)
    print("ABORTRECV", c, flush=True)


if __name__ == "__main__":
    main()
