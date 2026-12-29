"""Drive the hbm burst test over MQTT and read the device's HBM lines from a serial capture.

drive.py BROKER PORT PREFIX CAPTURE OUT [--phases abc] [--mqtt-s 600] [--chain-s 600] [--waves "..."]
Phase a: MQTT bursts (count x payload size) until mqtt-s elapsed; b: chain mode; c: worst-case pending list.
Prints one RESULT line per step to OUT (and stdout).
"""

import argparse
from pathlib import Path
import re
import time

import paho.mqtt.client as mqtt

HBM = re.compile(r"HBM (\w+) (.*)")


def kv(s):
    return dict(re.findall(r"(\w+)=([\d,/]+)", s))


class Dev:
    def __init__(self, cap):
        self.cap = cap

    def lines(self):
        return Path(self.cap).read_bytes().decode(errors="replace").splitlines()

    def count(self, pat):
        return sum(pat in line for line in self.lines())

    def last(self, tag, after=0):
        found = None
        for i, line in enumerate(self.lines()):
            m = HBM.search(line)
            if m and m[1] == tag and i >= after:
                found = (i, kv(m[2]))
        return found

    def nlines(self):
        return len(self.lines())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("broker")
    ap.add_argument("port", type=int)
    ap.add_argument("prefix")
    ap.add_argument("cap")
    ap.add_argument("out")
    ap.add_argument("--phases", default="abc")
    ap.add_argument("--mqtt-s", type=int, default=600)
    ap.add_argument("--chain-s", type=int, default=600)
    ap.add_argument("--chain", default="300 20")
    ap.add_argument(
        "--waves",
        default="wave 50 3 64;wave 100 3 32;wave 100 3 64;cancel 50 64;cancel 100 64;defer 50 64;defer 100 64;"
        "rearm 100 64;rearm 100 64",
    )
    ap.add_argument("--wave-reps", type=int, default=3)
    ap.add_argument(
        "--bursts", default="200x16,1000x128,200x512,5000x512,1000x16,5000x64"
    )
    a = ap.parse_args()
    dev = Dev(a.cap)
    out = Path(a.out).open("a", encoding="utf-8")  # noqa: SIM115 - kept open for the whole run

    def log(s):
        line = f"{time.strftime('%H:%M:%S')} {s}"
        print(line, flush=True)
        out.write(line + "\n")
        out.flush()

    c = mqtt.Client(client_id=f"drv-{a.prefix}")
    c.connect(a.broker, a.port, 60)
    c.loop_start()
    time.sleep(1)

    def cmd(s):
        # a lost broker leaves the PUBACK pending; give up so the probe counts as NOREPLY instead of hanging
        info = c.publish(f"{a.prefix}/cmd", s, qos=1)
        try:
            info.wait_for_publish(timeout=10)
        except (RuntimeError, ValueError):  # not connected or queue full
            return False
        return info.is_published()

    def ask(word):
        # send rep or win and wait up to 10 s for the matching REP or WIN line
        n = dev.nlines()
        if not cmd(word):
            return None
        for _ in range(40):
            time.sleep(0.25)
            if r := dev.last(word.upper(), n):
                return r[1]
        return None

    noreply = 0

    def win(label):
        nonlocal noreply
        r = ask("win")
        noreply += r is None
        log(
            f"RESULT {label} "
            + (" ".join(f"{k}={v}" for k, v in r.items()) if r else "NOREPLY")
        )

    def rep():
        return ask("rep")

    boots0 = dev.count("HBMBOOT")
    log(f"START prefix={a.prefix} boots_in_capture={boots0}")
    win("baseline")

    if "a" in a.phases:
        bursts = [tuple(int(v) for v in b.split("x")) for b in a.bursts.split(",")]
        t_end = time.time() + a.mqtt_s
        sent_total = 0
        i = 0
        while time.time() < t_end:
            n, size = bursts[i % len(bursts)]
            i += 1
            bb = dev.count("HBMBOOT")
            r0 = rep()
            m0 = int(r0["m"].split(",")[0]) if r0 else -1
            body = b"y" * max(size - 9, 0)
            t0 = time.time()
            for k in range(n):
                c.publish(f"{a.prefix}/b", b"%08u|" % k + body, qos=0)
            t_pub = time.time() - t0
            sent_total += n
            # wait until the device stops counting
            last = -1
            stable = 0
            t1 = time.time()
            while time.time() - t1 < 180:
                time.sleep(2)
                r = rep()
                if not r:
                    continue
                cur = int(r["m"].split(",")[0])
                if cur == last:
                    stable += 1
                    if stable >= 2:
                        break
                else:
                    stable = 0
                last = cur
            got = last - m0 if m0 >= 0 else -1
            b1 = dev.count("HBMBOOT")
            win(
                f"burst resets={b1 - bb} n={n} size={size} pub_s={t_pub:.1f} drain_s={time.time() - t0:.1f} got={got}"
            )
        log(
            f"PHASE_A_END sent_total={sent_total} boots={dev.count('HBMBOOT') - boots0}"
        )

    if "b" in a.phases:
        par, que = a.chain.split()
        if not cmd(f"chain {par} {que} {a.chain_s}"):
            noreply += 1
            log("NOACK chain")
        t_end = time.time() + a.chain_s + 3
        # a reboot stops the chain, so every later window is invalid too (phase_resets counts from the phase start)
        p0 = dev.count("HBMBOOT")
        while time.time() < t_end:
            b0 = dev.count("HBMBOOT")
            time.sleep(30)
            b1 = dev.count("HBMBOOT")
            win(f"chain resets={b1 - b0} phase_resets={b1 - p0} par={par} que={que}")
        time.sleep(3)
        win("chain end")
        log(f"PHASE_B_END boots={dev.count('HBMBOOT') - boots0}")

    if "c" in a.phases:
        for rnd in range(a.wave_reps):
            for w in a.waves.split(";"):
                b0 = dev.count("HBMBOOT")
                win("pre")
                if not cmd(w):
                    noreply += 1
                    log(f"NOACK {w}")
                time.sleep(2.5 if w.startswith("wave") else 1.5)
                resets = dev.count("HBMBOOT") - b0
                win(f"{w} round={rnd} resets={resets}")
                if resets:
                    log(f"RESET during {w}")
                    time.sleep(10)
        log(f"PHASE_C_END boots={dev.count('HBMBOOT') - boots0}")
    win("final")
    log(
        f"END boots={dev.count('HBMBOOT') - boots0} resets_seen={dev.count('rst cause') + dev.count('Exception')} "
        f"noreply={noreply}"
    )
    c.loop_stop()
    return 1 if noreply else 0


if __name__ == "__main__":
    raise SystemExit(main())
