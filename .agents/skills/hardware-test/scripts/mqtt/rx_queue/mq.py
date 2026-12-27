"""mq.py BROKER PORT PREFIX CAPTURE OUT STEPS [options]: MQTT receive path steps against a common.yaml device.

BROKER PORT is the broker itself (not the proxy); PREFIX the device name; CAPTURE its live serial capture. Steps
(comma list): func, big, big2, cut2, seq, burst1, ret, ovr, flood, slow. The cut steps arm
mqproxy.py on 127.0.0.1:--ctrl. Results append to OUT (and stdout) as RESULT lines.
"""

import argparse
import pathlib
import re
import socket
import sys
import time

import paho.mqtt.client as mqtt

HBM = re.compile(r"HBM (\w+) (.*)")


def kv(s):
    return dict(re.findall(r"(\w+)=([\d,/]+)", s))


class Unresponsive(Exception):
    """The device sent no report, heartbeat or reconnect in time (a reset or a hang)."""


def ctrl(port, line):
    """Send one control line to mqproxy.py."""
    with socket.create_connection(("127.0.0.1", port), timeout=10) as s:
        s.sendall(f"{line}\n".encode())
        if not s.recv(10).startswith(b"ok"):
            raise RuntimeError(f"mqproxy.py did not accept {line!r}")


def logger(path):
    out = pathlib.Path(path).open("a", encoding="utf-8")  # noqa: SIM115

    def log(s):
        line = f"{time.strftime('%H:%M:%S')} {s}"
        print(line, flush=True)
        out.write(line + "\n")
        out.flush()

    return log


class Dev:
    """The device's live serial capture."""

    def __init__(self, cap):
        self.cap = cap

    def lines(self):
        return pathlib.Path(self.cap).read_bytes().decode(errors="replace").splitlines()

    def count(self, pat, after=0):
        return sum(pat in line for line in self.lines()[after:])

    def grep(self, pat, after=0):
        return [ln for ln in self.lines()[after:] if pat in ln]

    def nlines(self):
        return len(self.lines())

    def last(self, tag, after=0):
        found = None
        for line in self.lines()[after:]:
            m = HBM.search(line)
            if m and m[1] == tag:
                found = kv(m[2])
        return found

    def wait(self, pat, after, timeout):
        """Seconds until a line with pat shows up after line `after`, or None."""
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.count(pat, after):
                return time.time() - t0
            time.sleep(0.3)
        return None

    def next_hbm(self, tag, timeout=15):
        """The values of the next `HBM <tag>` line."""
        n = self.nlines()
        t0 = time.time()
        while time.time() - t0 < timeout:
            if r := self.last(tag, n):
                return r
            time.sleep(0.5)
        return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("broker")
    ap.add_argument("port", type=int)
    ap.add_argument("prefix")
    ap.add_argument("cap")
    ap.add_argument("out")
    ap.add_argument("steps")
    ap.add_argument("--ctrl", type=int, default=18855, help="mqproxy.py control port")
    ap.add_argument("--big", default="8192,8193")
    ap.add_argument("--cutsize", type=int, default=4000)
    ap.add_argument("--ret", type=int, default=300)
    ap.add_argument("--boots", type=int, default=3)
    ap.add_argument("--busy-ms", type=int, default=30)
    ap.add_argument("--slow-n", type=int, default=200)
    ap.add_argument("--flood-reps", type=int, default=3)
    ap.add_argument("--flood-n", type=int, default=5000)
    ap.add_argument("--flood-busy", type=int, default=300)
    ap.add_argument("--flood-s", type=int, default=25)
    ap.add_argument("--flood-size", type=int, default=64)
    ap.add_argument(
        "--inj-max", type=int, help="the config's max_payload_size, for ovr's inject"
    )
    ap.add_argument("--cut-rounds", type=int, default=5)
    ap.add_argument("--cut-at", type=int, default=300)
    ap.add_argument("--extra-drops", type=int, default=3)
    ap.add_argument("--slow-reps", type=int, default=3)
    ap.add_argument("--seq-s", type=int, default=90)
    ap.add_argument("--seq-rate", type=float, default=60)
    ap.add_argument("--seq-bursts", type=int, default=5)
    ap.add_argument("--seq-burst-n", type=int, default=300)
    ap.add_argument("--seq-gap-s", type=float, default=4)
    a = ap.parse_args()
    dev = Dev(a.cap)
    log = logger(a.out)
    P = a.prefix

    c = mqtt.Client(client_id=f"mqd-{P}")
    c.connect(a.broker, a.port, 60)
    c.loop_start()
    time.sleep(1)

    def pub(t, p, qos=1, retain=False):
        c.publish(t, p, qos=qos, retain=retain).wait_for_publish(timeout=10)

    def cmd(s):
        pub(f"{P}/cmd", s)

    def report(tag="REP", need=True):
        n = dev.nlines()
        cmd("rep" if tag == "REP" else "win")
        for _ in range(60):
            time.sleep(0.25)
            if r := dev.last(tag, n):
                return r
        if need:
            raise Unresponsive(f"no HBM {tag}")
        return None

    def reconnected(n0, timeout=60):
        if dev.wait("HBMEV CONNECTED", n0, timeout) is None:
            raise Unresponsive("no reconnect")

    def boots():
        return dev.count("HBMBOOT")

    def reboot():
        n = dev.nlines()
        cmd("reboot")
        if dev.wait("HBMBOOT", n, 60) is None:
            raise Unresponsive("no boot after reboot")
        reconnected(n, 90)
        time.sleep(8)  # retained flood, subscriptions settle

    def wait_lines(pat, n0, want, timeout=10):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if dev.count(pat, n0) >= want:
                break
            time.sleep(0.3)
        return dev.grep(pat, n0)

    failed = False
    for step in a.steps.split(","):
        b0 = boots()
        try:
            if step == "func":
                cases = [
                    (f"{P}/f/msg", b"hello", "HBMF msg len=5 hex=68656c6c6f"),
                    (f"{P}/f/msg", b"", "HBMF msg len=0 hex="),
                    (f"{P}/f/msg", b"ab\x00cd", "HBMF msg len=5 hex=6162006364"),
                    (f"{P}/f/msg", b"ON", "HBMF msg filtered ON"),
                    (f"{P}/f/msg", b"ONX", "HBMF msg len=3 hex=4f4e58"),
                    (f"{P}/f/sensor", b"12.5", "HBMF sensor 12.500"),
                    (f"{P}/f/sensor", b"-3", "HBMF sensor -3.000"),
                    (f"{P}/f/sensor", b"abc", "HBMF sensor nan"),
                    (f"{P}/f/sensor", b"", "HBMF sensor nan"),
                    (
                        f"{P}/f/text",
                        b"hello world",
                        "HBMF text len=11 hex=68656c6c6f20776f726c64 'hello world'",
                    ),
                    (f"{P}/f/text", b"", "HBMF text len=0 hex= ''"),
                    (f"{P}/f/text", b"x\x00y", "HBMF text len=3 hex=780079 'x'"),
                    (f"{P}/f/json", b'{"a":42,"s":"hi"}', "HBMF json a=42 s=hi"),
                    (f"{P}/f/json", b'{"a":7}', "HBMF json a=7 s=none"),
                    (f"{P}/f/json", b"not json", None),
                    (f"{P}/f/json", b"", None),
                    (f"{P}/f/wild/q1/x", b"w1", "HBMF wild 'w1'"),
                    (
                        f"{P}/f/abcdefghijklmnopqrstuvwxyz0123456789/abcdefghijklmnopqrstuvwxyz0123456789/end",
                        b"longtopic",
                        "HBMF long len=9 'longtopic'",
                    ),
                    (
                        f"{P}/f/text",
                        b"z" * 600,
                        "HBMF text len=600 hex=7a7a7a7a7a7a7a7a7a7a7a7a",
                    ),
                ]

                def hbmf(n0):
                    return [ln.split("HBMF ", 1)[1] for ln in dev.grep("HBMF", n0)]

                def matched(got, w):
                    # sensor nan may print as nan or -nan
                    return any(
                        g.startswith(w) or (w.endswith("nan") and "nan" in g)
                        for g in got
                    )

                ok = 0
                for t, p, want in cases:
                    n0 = dev.nlines()
                    t_pub = time.time()
                    pub(t, p)
                    w = want.split("HBMF ", 1)[1] if want else None
                    while time.time() - t_pub < (2.0 if w is None else 6.0):
                        time.sleep(0.2)
                        if w and matched(hbmf(n0), w):
                            break
                    dt = time.time() - t_pub
                    time.sleep(0.6)
                    got = hbmf(n0)
                    good = not got if w is None else matched(got, w)
                    # the payload filter must fire for ON only
                    if w and "filtered" not in w:
                        good = good and not any("filtered" in g for g in got)
                    ok += good
                    log(
                        f"RESULT func topic={t[len(P) :][:40]} payload={p[:20]!r} want={want!r} got={[g[:60] for g in got]} wait_s={dt:.1f} {'OK' if good else 'BAD'}"
                    )
                report()  # the no-output cases also pass on a dead device
                failed |= ok < len(cases)
                log(f"RESULT funcsum ok={ok}/{len(cases)} resets={boots() - b0}")
            elif step in ("big", "big2"):
                topic = f"{P}/{step}"
                tag = "HBMBIG2" if step == "big2" else "HBMBIG"
                r0 = report()
                for rep in range(3):
                    for size in [int(x) for x in a.big.split(",")]:
                        n0 = dev.nlines()
                        body = bytes((i * 7 + 3) & 0xFF for i in range(size))
                        pub(topic, body)
                        lines = wait_lines(
                            tag + " ", n0, 1, timeout=8 if size > 20000 else 4
                        )
                        drop = dev.grep("Dropped", n0)
                        r = report()
                        log(
                            f"RESULT {step} size={size} rep={rep} dispatched={len(lines)} sum_ok={any(f'sum={sum(body)}' in ln for ln in lines)} dropped_log={len(drop)} free={r and r['free']} resets={boots() - b0}"
                        )
                r1 = report()
                log(
                    f"RESULT {step}sum free_before={r0 and r0['free']} free_after={r1 and r1['free']} resets={boots() - b0}"
                )
            elif step == "burst1":
                for bt in range(a.boots):
                    reboot()
                    time.sleep(5)
                    report("WIN")
                    r0 = report()
                    n0 = dev.nlines()
                    m0 = int(r0["m"].split(",")[0])
                    body = b"y" * 55
                    for k in range(100):
                        c.publish(f"{P}/b", b"%08u|" % k + body, qos=0)
                    time.sleep(6)
                    w = report("WIN")
                    got = int(w["m"].split(",")[0]) - m0
                    log(
                        f"RESULT burst1 boot={bt} pre_free={r0['free']} wmin={w['wmin']} drop={int(r0['free']) - int(w['wmin'])} pre_blk={r0['blk']} wminblk={w['wminblk']} wbmax={w['wbmax']} got={got} resets={boots() - b0 - bt - 1}"
                    )
            elif step == "seq":
                # sequence-numbered stream and bursts while the main loop is busy: every message once, in order
                r0 = report("WIN")  # WIN also starts a new window for wmin and wbmax
                n0 = dev.nlines()
                cmd(f"busy {a.busy_ms} {a.seq_s + 60}")
                time.sleep(1)
                seq = 0
                t_end = time.time() + a.seq_s
                body = b"q" * 55
                while time.time() < t_end:
                    c.publish(f"{P}/b", b"%08u|" % seq + body, qos=0)
                    seq += 1
                    time.sleep(1 / a.seq_rate)
                for _ in range(a.seq_bursts):
                    for _ in range(a.seq_burst_n):
                        c.publish(f"{P}/b", b"%08u|" % seq + body, qos=0)
                        seq += 1
                    time.sleep(a.seq_gap_s)
                last, stable = -1, 0
                for _ in range(120):
                    time.sleep(2)
                    r = report(need=False)
                    if r is None:
                        if boots() != b0:
                            break
                        continue
                    cur = int(r["m"].split(",")[0])
                    if cur == last:
                        stable += 1
                        if stable >= 2:
                            break
                    else:
                        stable = 0
                    last = cur
                cmd("busy 0 0")
                r1 = report("WIN")

                def d(k, r0=r0, r1=r1):
                    return int(r1[k]) - int(r0[k])

                got = int(r1["m"].split(",")[0]) - int(r0["m"].split(",")[0])
                log(
                    f"RESULT seq sent={seq} got={got} in_order={d('sok')} restarts={d('srst')} gaps={d('sgap')} gap_msgs={d('sgapn')} back={d('sback')} wmin={r1['wmin']} wbmax={r1['wbmax']} drop_logs={dev.count('Dropped', n0)} resets={boots() - b0}"
                )
            elif step == "ovr":
                # over-long topic from the network (backend limit) and over-long payload handed to on_message()
                r0 = report()
                m0 = r0["m"].split(",")[3]
                long_t = f"{P}/ret/" + "t" * 190
                for _ in range(3):
                    pub(long_t, b"x")
                time.sleep(2)
                r1 = report()
                log(
                    f"RESULT ovr longtopic len={len(long_t)} dispatched={int(r1['m'].split(',')[3]) - int(m0)} free_before={r0['free']} free_after={r1['free']} resets={boots() - b0}"
                )
                if a.inj_max is None:
                    failed = True
                    log("RESULT ovr inject skipped: pass --inj-max (the config's maxp)")
                    continue
                for size in (a.inj_max + 1, a.inj_max, a.inj_max + 1):
                    n0 = dev.nlines()
                    cmd(f"inject {size}")
                    time.sleep(2)
                    warn = [ln[-90:] for ln in dev.grep("too long", n0)]
                    got = dev.grep("HBMBIG2", n0)
                    r = report()
                    log(
                        f"RESULT ovr inject size={size} dispatched={len(got)} warn={warn} unsupported={dev.count('HBMINJ unsupported', n0)} free={r and r['free']} resets={boots() - b0}"
                    )
            elif step == "cut2":
                # LibreTiny keeps a cut-off message until the next message's first chunk: measure it from the periodic
                # HBM T lines, which need no message
                def t_free():
                    if r := dev.next_hbm("T"):
                        return int(r["free"])
                    raise Unresponsive("no HBM T")

                time.sleep(3)
                report()
                base = t_free()
                for rnd in range(a.cut_rounds):
                    n0 = dev.nlines()
                    ctrl(a.ctrl, f"cut {P}/cut {a.cut_at} 0.4")
                    pub(f"{P}/cut", b"C" * a.cutsize)
                    reconnected(n0)
                    held1 = t_free()
                    # more disconnects with no message in between
                    for _ in range(a.extra_drops):
                        n2 = dev.nlines()
                        ctrl(a.ctrl, f"drop {P}-")
                        reconnected(n2)
                    held2 = t_free()
                    # then the next message (the rep command)
                    report()
                    after = t_free()
                    log(
                        f"RESULT cut2 rnd={rnd} base={base} after_cut={held1} after_{a.extra_drops}_drops={held2} after_next_msg={after} held={base - held1} disp={dev.count('HBMCUT', n0)} resets={boots() - b0}"
                    )
            elif step == "flood":
                # the main loop spins while a flood arrives, so the queue (dev: the defers) grows until allocations fail
                # in the network context; light handler (counter only) so the drain itself allocates little
                for rnd in range(a.flood_reps):
                    time.sleep(3)
                    r0 = report("WIN")
                    m0 = int(r0["m"].split(",")[3])
                    n0 = dev.nlines()
                    bb = boots()
                    cmd(f"busy {a.flood_busy} {a.flood_s}")
                    time.sleep(0.5)
                    body = b"f" * (a.flood_size - 9)
                    t0 = time.time()
                    for k in range(a.flood_n):
                        c.publish(f"{P}/ret/flood", b"%08u|" % k + body, qos=0)
                    time.sleep(max(0, t0 + a.flood_s + 5 - time.time()))
                    cmd("busy 0 0")
                    time.sleep(5)
                    r1 = None
                    for _ in range(6):
                        r1 = report(need=False)
                        if r1:
                            break
                        time.sleep(5)
                    drops = dev.count("Dropped", n0)
                    got = (
                        int(r1["m"].split(",")[3]) - m0 if r1 and boots() == bb else -1
                    )
                    log(
                        f"RESULT flood rnd={rnd} n={a.flood_n} got={got} drop_logs={drops} free_before={r0['free']} free_after={r1 and r1['free']} wmin={r1 and r1['wmin']} responsive={r1 is not None} resets={boots() - bb}"
                    )
                    if r1 is None:
                        raise Unresponsive("no HBM REP after the flood")
            elif step == "slow":
                for rep in range(a.slow_reps):
                    time.sleep(3)
                    report("WIN")
                    n0 = dev.nlines()
                    t0 = time.time()
                    for k in range(a.slow_n):
                        c.publish(f"{P}/slow", b"%08u|" % k + b"s" * 20, qos=0)
                    while time.time() - t0 < 90 and dev.count("HBMSLOW", n0) < a.slow_n:
                        time.sleep(0.5)
                    t_done = time.time() - t0
                    time.sleep(3)
                    w = report("WIN")
                    lines = dev.lines()[n0:]
                    slow = [ln for ln in lines if "HBMSLOW" in ln]
                    longop = [ln for ln in lines if "took a long time" in ln]
                    wifi = [
                        ln
                        for ln in lines
                        if "[wifi" in ln and ("isconnect" in ln or "Connecting" in ln)
                    ]
                    mq = [ln for ln in lines if "HBMEV DISCONNECTED" in ln]
                    log(
                        f"RESULT slow rep={rep} n={a.slow_n} handled={len(slow)} done_s={t_done:.1f} wgap={w and w['wgap']} longop={len(longop)} longop_lines={[ln[-90:] for ln in longop[:3]]} wifi={len(wifi)} mqtt_disc={len(mq)} resets={boots() - b0} wdt={dev.count('rst cause:4') + dev.count('Soft WDT') + dev.count('wdt reset')}"
                    )
            elif step == "ret":
                body = b"r" * 55
                for k in range(a.ret):
                    c.publish(
                        f"{P}/ret/{k:04d}", b"%08u|" % k + body, qos=1, retain=True
                    )
                time.sleep(2)
                try:
                    for bt in range(a.boots):
                        n_before = boots()
                        reboot()
                        time.sleep(6)
                        w = report("WIN")
                        log(
                            f"RESULT ret boot={bt} n={a.ret} got={w['m'].split(',')[3]} wmin={w['wmin']} wminblk={w['wminblk']} min={w['min']} wbmax={w['wbmax']} free={w['free']} resets={boots() - n_before - 1}"
                        )
                finally:
                    for k in range(a.ret):
                        c.publish(f"{P}/ret/{k:04d}", b"", qos=1, retain=True)
                    time.sleep(2)
        except Unresponsive as e:
            # the device reset or stopped answering, which is what the steps look for
            failed = True
            log(f"RESULT {step} unresponsive ({e}) resets={boots() - b0}")
    log(
        f"END boots={boots()} exceptions={dev.count('Exception')} oom={dev.count('OOM')}"
    )
    c.loop_stop()
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
