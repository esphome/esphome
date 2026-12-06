"""dc.py HOST PREFIX CAPTURE OUT N MODES [--burst]: force N MQTT disconnects of one device per mode.

Modes (comma list): kill (stop and restart the broker), drop (mqproxy.py closes the device's link), takeover (a client
connects with the device's client id), mqdis (the device calls disable() from the main loop, enable() 800 ms later).
Starts its own mosquitto from mosq.conf moved to --port (18856, output to mosq-dc.log) and stops it by PID, so other
runs keep their broker; the device reaches it through mqproxy.py on 18857 with control port 18858 (--ctrl). HOST is this
machine's address the publisher and the takeover client use. --burst sends a sequence-numbered burst on <prefix>/b
while each disconnect happens and 100 more after the reconnect, for the order counters (sback, sgap).
Per event: on_disconnect runs (HBMEV DISCONNECTED) against 'Disconnected:' log lines, reconnect time and resets.
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
import threading
import time

from mq import Dev, ctrl, logger
import paho.mqtt.client as mqtt

D = Path(__file__).resolve().parent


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
    log = logger(a.out)
    dev = Dev(a.cap)
    mlog = D / "mosq-dc.log"
    fd, name = tempfile.mkstemp(suffix=".conf")
    os.close(fd)
    conf = Path(name)
    conf.write_text(
        (D / "mosq.conf")
        .read_text(encoding="utf-8")
        .replace("listener 18853", f"listener {a.port}"),
        encoding="utf-8",
    )

    def start_broker():
        with mlog.open("a", encoding="utf-8") as f:
            b = subprocess.Popen(["mosquitto", "-c", str(conf)], stdout=f, stderr=f)
        time.sleep(1)
        if b.poll() is not None:
            # usually a leftover broker holding the port; kill mode would not reach it
            raise SystemExit(f"mosquitto exited, see {mlog}")
        return b

    broker = start_broker()
    pub = mqtt.Client(client_id=f"dcpub-{p}")
    try:
        log(f"START {p} broker_pid={broker.pid}")
        if dev.wait("HBMEV CONNECTED", 0, 90) is None:
            raise SystemExit("the device never connected")
        pub.connect(a.host, a.port, 30)
        pub.loop_start()
        seq = [0]

        def burst(n, rate):
            for _ in range(n):
                # while the broker is down the publish fails; count only what left, or sgap blames the device
                if pub.publish(f"{p}/b", b"%08u|" % seq[0] + b"q" * 40, qos=0).rc == 0:
                    seq[0] += 1
                time.sleep(1 / rate)

        time.sleep(3)
        base = dev.next_hbm("T")
        log(f"BASE free={base and base['free']}")
        for mode in a.modes.split(","):
            ok = 0
            for k in range(a.n):
                n0 = dev.nlines()
                b0 = dev.count("HBMBOOT")
                th = None
                if a.burst:
                    th = threading.Thread(target=burst, args=(300, 150))
                    th.start()
                    time.sleep(0.6 + (k % 5) * 0.15)
                t_fault = time.time()
                if mode == "kill":
                    broker.terminate()
                    broker.wait(10)
                    time.sleep(2 + (k % 3))
                    broker = start_broker()
                elif mode == "drop":
                    ctrl(a.ctrl, f"drop {p}-")
                elif mode == "takeover":
                    ids = re.findall(
                        r"as (" + re.escape(p) + r"-\w+)",
                        mlog.read_text(encoding="utf-8"),
                    )
                    c = mqtt.Client(client_id=ids[-1] if ids else f"{p}-x")
                    c.connect(a.host, a.port, 30)
                    c.loop_start()
                    time.sleep(0.5)
                    c.disconnect()
                    c.loop_stop()
                elif mode == "mqdis":
                    pub.publish(f"{p}/cmd", b"mqdis 800", qos=0)
                rc = dev.wait("HBMEV CONNECTED", n0, 60)
                rs = None if rc is None else round(time.time() - t_fault, 1)
                if th:
                    th.join()
                time.sleep(2)
                if a.burst:
                    burst(100, 100)
                    time.sleep(2)
                disc = dev.count("HBMEV DISCONNECTED", n0)
                reason = [
                    ln.split("Disconnected: ", 1)[1].strip()
                    for ln in dev.lines()[n0:]
                    if "[mqtt" in ln and "Disconnected: " in ln
                ]
                t = dev.next_hbm("T") or {}
                resets = dev.count("HBMBOOT") - b0
                good = (
                    rs is not None
                    and disc >= 1
                    and disc == len(reason)
                    and resets == 0
                    and bool(t)  # alive after the reconnect
                )
                ok += good
                log(
                    f"RESULT dc mode={mode} k={k} on_disconnect={disc} reason_lines={len(reason)} "
                    f"reasons={sorted(set(reason))} reconnect_s={rs} free={t.get('free')} "
                    f"sback={t.get('sback')} sgap={t.get('sgap')} resets={resets} {'OK' if good else 'BAD'}"
                )
            log(f"RESULT dcsum mode={mode} ok={ok}/{a.n}")
        time.sleep(5)
        fin = dev.next_hbm("T") or {}
        log(
            f"END base_free={base and base['free']} final_free={fin.get('free')} sent={seq[0]} boots={dev.count('HBMBOOT')}"
        )
    finally:
        # a leftover broker would hold the port and the next run would test against it
        pub.loop_stop()
        broker.terminate()
        broker.wait(10)
        conf.unlink()


if __name__ == "__main__":
    main()
