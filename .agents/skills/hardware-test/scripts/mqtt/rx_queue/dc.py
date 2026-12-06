"""dc.py HOST PREFIX CAPTURE OUT N MODES [--burst]: force N MQTT disconnects of one device per mode.

Modes (comma list): kill (stop and restart the broker), drop (mqproxy.py closes the device's link), takeover (a client
connects with the device's client id), mqdis (the device calls disable() from the main loop, enable() 800 ms later).
Starts its own mosquitto with mosq-dc.conf (port 18856, output to mosq-dc.log) and stops it by PID, so other runs keep
their broker; the device reaches it through mqproxy.py on 18857 with control port 18858 (--ctrl). HOST is this
machine's address the publisher and the takeover client use. --burst sends a sequence-numbered burst on <prefix>/b
while each disconnect happens and 100 more after the reconnect, for the order counters (sback, sgap).
Per event: on_disconnect runs (HBMEV DISCONNECTED) against 'Disconnected:' log lines, reconnect time and resets.
"""

import argparse
from pathlib import Path
import re
import socket
import subprocess
import threading
import time

import paho.mqtt.client as mqtt

D = Path(__file__).resolve().parent
HBM_T = re.compile(r"HBM T (.*)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("prefix")
    ap.add_argument("cap")
    ap.add_argument("out")
    ap.add_argument("n", type=int)
    ap.add_argument("modes")
    ap.add_argument("--port", type=int, default=18856)
    ap.add_argument("--ctrl", type=int, default=18858)
    ap.add_argument("--burst", action="store_true")
    a = ap.parse_args()
    p = a.prefix
    out = Path(a.out).open("a", encoding="utf-8")  # noqa: SIM115
    mlog = D / "mosq-dc.log"

    def log(s):
        line = f"{time.strftime('%H:%M:%S')} {s}"
        print(line, flush=True)
        out.write(line + "\n")
        out.flush()

    def lines():
        return Path(a.cap).read_bytes().decode(errors="replace").splitlines()

    def cnt(pat, after=0):
        return sum(pat in ln for ln in lines()[after:])

    def wait(pat, n0, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if cnt(pat, n0) >= 1:
                return time.time() - t0
            time.sleep(0.3)
        return None

    def start_broker():
        with mlog.open("a", encoding="utf-8") as f:
            return subprocess.Popen(
                ["mosquitto", "-c", str(D / "mosq-dc.conf")], stdout=f, stderr=f
            )

    def next_t():
        n = len(lines())
        t0 = time.time()
        while time.time() - t0 < 15:
            found = [m[1] for ln in lines()[n:] if (m := HBM_T.search(ln))]
            if found:
                return dict(re.findall(r"(\w+)=(\d+)", found[-1]))
            time.sleep(0.5)
        return None

    broker = start_broker()
    time.sleep(1)
    log(f"START {p} broker_pid={broker.pid}")
    if wait("HBMEV CONNECTED", 0, 90) is None:
        log("never connected")
    pub = mqtt.Client(client_id=f"dcpub-{p}")
    while True:
        try:
            pub.connect(a.host, a.port, 30)
            break
        except OSError:
            time.sleep(0.5)
    pub.loop_start()
    seq = [0]

    def burst(n, rate):
        for _ in range(n):
            pub.publish(f"{p}/b", b"%08u|" % seq[0] + b"q" * 40, qos=0)
            seq[0] += 1
            time.sleep(1 / rate)

    time.sleep(3)
    base = next_t()
    log(f"BASE free={base and base['free']}")
    for mode in a.modes.split(","):
        ok = 0
        for k in range(a.n):
            n0 = len(lines())
            b0 = cnt("HBMBOOT")
            th = None
            if a.burst:
                th = threading.Thread(target=burst, args=(300, 150))
                th.start()
                time.sleep(0.6 + (k % 5) * 0.15)
            if mode == "kill":
                broker.terminate()
                broker.wait(10)
                time.sleep(2 + (k % 3))
                broker = start_broker()
            elif mode == "drop":
                with socket.create_connection(("127.0.0.1", a.ctrl)) as so:
                    so.sendall(f"drop {p}-\n".encode())
                    so.recv(10)
            elif mode == "takeover":
                ids = re.findall(
                    r"as (" + re.escape(p) + r"-\w+)", mlog.read_text(encoding="utf-8")
                )
                c = mqtt.Client(client_id=ids[-1] if ids else f"{p}-x")
                c.connect(a.host, a.port, 30)
                c.loop_start()
                time.sleep(0.5)
                c.disconnect()
                c.loop_stop()
            elif mode == "mqdis":
                pub.publish(f"{p}/cmd", b"mqdis 800", qos=0)
            if th:
                th.join()
            rc = wait("HBMEV CONNECTED", n0, 60)
            time.sleep(2)
            if a.burst:
                burst(100, 100)
                time.sleep(2)
            disc = cnt("HBMEV DISCONNECTED", n0)
            reason = [
                ln.split("Disconnected: ", 1)[1].strip()
                for ln in lines()[n0:]
                if "[mqtt" in ln and "Disconnected: " in ln
            ]
            t = next_t() or {}
            resets = cnt("HBMBOOT") - b0
            good = rc is not None and disc >= 1 and disc == len(reason) and resets == 0
            ok += good
            log(
                f"RESULT dc mode={mode} k={k} on_disconnect={disc} reason_lines={len(reason)} "
                f"reasons={sorted(set(reason))} reconnect_s={rc and round(rc, 1)} free={t.get('free')} "
                f"sback={t.get('sback')} sgap={t.get('sgap')} resets={resets} {'OK' if good else 'BAD'}"
            )
        log(f"RESULT dcsum mode={mode} ok={ok}/{a.n}")
    time.sleep(5)
    fin = next_t() or {}
    log(
        f"END base_free={base and base['free']} final_free={fin.get('free')} sent={seq[0]} boots={cnt('HBMBOOT')}"
    )
    pub.loop_stop()
    broker.terminate()
    broker.wait(10)


if __name__ == "__main__":
    main()
