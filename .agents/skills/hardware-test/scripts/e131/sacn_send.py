"""Hand-built E1.31 (sACN) sender for receiver tests: several sources in one run, unicast, no sacn library.

sacn_send.py HOST DURATION --src SPEC [--src SPEC ...] [--log FILE]

SPEC is comma-separated key=value pairs (colour uses r:g:b):
  name=A        source name (also the log tag)
  cid=01        one hex byte repeated over the 16-byte CID (or 32 hex digits)
  prio=100      priority (0-255; >200 is invalid per E1.31)
  prio2=50 swap=5   alternate prio and prio2 every `swap` seconds
  color=255:0:0 colour of every pixel; px=10 pixels (count = 1 + 3*px)
  uni=1 fps=40 start=0 stop=DURATION (seconds from run start)
  term=1        after stop send 3 Stream_Terminated packets (E1.31 6.2.6), termgap=0.005 s apart
  preview=1     set Preview_Data on every packet
  seq=0         first sequence number
  oos=N         after every N packets send one packet with sequence-5 in blue (out of sequence)
  bad=count0|over|acn|acnlast   send malformed packets (blue): property count 0, or a count of 1+3*px
                with only the start code and one pixel in the datagram; acn/acnlast: a full packet whose
                12-byte ACN packet identifier has its first / last byte changed
  onoff=S       send for S seconds, pause S seconds, repeat
  vary=1        lower each full channel by frame % 32, so every frame changes the pixels (frame age on the device)
Every source runs in its own thread; events are logged with wall-clock milliseconds.
"""

import argparse
import pathlib
import socket
import struct
import sys
import threading
import time

PORT = 5568
ACN_ID = b"ASC-E1.17\x00\x00\x00"
BAD_ACN_IDS = {"acn": b"BSC-E1.17\x00\x00\x00", "acnlast": b"ASC-E1.17\x00\x00\x01"}


def build(cid, name, prio, seq, options, uni, slots, count=None, acn=ACN_ID):
    """slots: DMX values after the start code. count: override property value count."""
    data = b"\x00" + bytes(slots)
    pcount = len(data) if count is None else count
    total = 125 + len(data)
    p = bytearray()
    p += struct.pack(">HH", 0x0010, 0x0000) + acn
    p += struct.pack(">HI", 0x7000 | (total - 16), 4) + cid
    p += struct.pack(">HI", 0x7000 | (total - 38), 2) + name.encode()[:63].ljust(
        64, b"\x00"
    )
    p += struct.pack(">BHBBH", prio, 0, seq & 0xFF, options, uni)
    p += struct.pack(">HBBHHH", 0x7000 | (total - 115), 2, 0xA1, 0, 1, pcount)
    p += data
    return bytes(p)


def parse(spec, duration):
    d = dict(kv.split("=", 1) for kv in spec.split(","))
    c = d.get("cid", "01")
    if len(c) not in (2, 32):
        sys.exit(f"cid must be 2 or 32 hex digits: {spec}")
    cid = bytes.fromhex(c) * 16 if len(c) == 2 else bytes.fromhex(c)
    r = {
        "name": d.get("name", "S"),
        "cid": cid,
        "prio": int(d.get("prio", 100)),
        "prio2": int(d["prio2"]) if "prio2" in d else None,
        "swap": float(d.get("swap", 5)),
        "color": tuple(int(x) for x in d.get("color", "255:0:0").split(":")),
        "px": int(d.get("px", 10)),
        "uni": int(d.get("uni", 1)),
        "fps": float(d.get("fps", 40)),
        "start": float(d.get("start", 0)),
        "stop": float(d.get("stop", duration)),
        "term": d.get("term", "0") == "1",
        "preview": d.get("preview", "0") == "1",
        "seq": int(d.get("seq", 0)),
        "oos": int(d.get("oos", 0)),
        "bad": d.get("bad"),
        "onoff": float(d.get("onoff", 0)),
        "vary": d.get("vary", "0") == "1",
        "termgap": float(d.get("termgap", 0.005)),
    }
    if d.keys() - r.keys() or r["bad"] not in (None, "count0", "over", *BAD_ACN_IDS):
        sys.exit(f"bad SPEC {spec}")
    return r


def now_ms():
    t = time.time()
    return time.strftime("%H:%M:%S", time.localtime(t)) + f".{int((t % 1) * 1000):03d}"


class Log:
    def __init__(self, path):
        self.path = pathlib.Path(path) if path else None
        self.lock = threading.Lock()

    def __call__(self, msg):
        line = f"[{now_ms()}] {msg}"
        with self.lock:
            print(line, flush=True)
            if self.path:
                with self.path.open("a", encoding="utf-8") as f:
                    f.write(line + "\n")


def run_source(sock, host, s, t0, log, stats, done):
    nm, seq = s["name"], s["seq"]
    slots = list(s["color"]) * s["px"]
    blue = [0, 0, 255] * s["px"]
    opts = 0x80 if s["preview"] else 0
    period = 1.0 / s["fps"]

    def tx(pkt, key):
        try:
            sock.sendto(pkt, (host, PORT))
            stats[key] = stats.get(key, 0) + 1
        except OSError:
            stats[nm + "_err"] = stats.get(nm + "_err", 0) + 1

    while time.monotonic() < t0 + s["start"]:
        time.sleep(0.005)
    log(
        f"{nm} START prio={s['prio']} cid={s['cid'][:2].hex()} px={s['px']} color={s['color']}"
        f"{' preview' if s['preview'] else ''}{' bad=' + s['bad'] if s['bad'] else ''}"
    )
    n = 0
    nxt = time.monotonic()
    last_prio = None
    paused = False
    while True:
        el = time.monotonic() - t0
        if el >= s["stop"]:
            break
        prio = s["prio"]
        if s["prio2"] is not None and int((el - s["start"]) / s["swap"]) % 2 == 1:
            prio = s["prio2"]
        if prio != last_prio:
            log(f"{nm} PRIO {prio}")
            last_prio = prio
        if s["onoff"]:
            off = int((el - s["start"]) / s["onoff"]) % 2 == 1
            if off != paused:
                log(f"{nm} {'PAUSE' if off else 'RESUME'}")
                paused = off
            if off:
                time.sleep(0.01)
                nxt = time.monotonic()
                continue
        if s["bad"] == "count0":
            pkt = build(s["cid"], nm, prio, seq, opts, s["uni"], blue[:3], count=0)
        elif s["bad"] == "over":
            pkt = build(
                s["cid"], nm, prio, seq, opts, s["uni"], blue[:3], count=1 + 3 * s["px"]
            )
        elif s["bad"] in BAD_ACN_IDS:
            pkt = build(
                s["cid"], nm, prio, seq, opts, s["uni"], blue, acn=BAD_ACN_IDS[s["bad"]]
            )
        else:
            if s["vary"]:
                slots = [v - (n % 32) if v > 200 else v for v in s["color"]] * s["px"]
            pkt = build(s["cid"], nm, prio, seq, opts, s["uni"], slots)
        tx(pkt, nm)
        seq = (seq + 1) & 0xFF
        n += 1
        if s["oos"] and n % s["oos"] == 0:
            tx(
                build(s["cid"], nm, prio, (seq - 5) & 0xFF, opts, s["uni"], blue),
                nm + "_oos",
            )
        nxt += period
        d = min(nxt, t0 + s["stop"]) - time.monotonic()
        if d > 0:
            time.sleep(d)
        else:
            nxt = time.monotonic()
    log(f"{nm} LAST seq={(seq - 1) & 0xFF} sent={n}")
    if s["term"]:
        for _ in range(3):
            tx(
                build(s["cid"], nm, s["prio"], seq, opts | 0x40, s["uni"], slots),
                nm + "_term",
            )
            seq = (seq + 1) & 0xFF
            time.sleep(s["termgap"])
        log(f"{nm} TERMINATED")
    done.append(nm)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("host")
    ap.add_argument("duration", type=float)
    ap.add_argument("--src", action="append", required=True)
    ap.add_argument("--log")
    a = ap.parse_args()
    log = Log(a.log)
    srcs = [parse(x, a.duration) for x in a.src]
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    stats, done = {}, []
    t0 = time.monotonic() + 0.2
    log(f"RUN duration={a.duration} sources={len(srcs)}")
    th = [
        threading.Thread(
            target=run_source, args=(sock, a.host, s, t0, log, stats, done), daemon=True
        )
        for s in srcs
    ]
    for t in th:
        t.start()
    for t in th:
        t.join(a.duration + 5)
    log(f"DONE stats={stats}")
    if any(k.endswith("_err") for k in stats):
        sys.exit("send errors, see stats")
    if len(done) != len(srcs):
        sys.exit(f"only {done} of {len(srcs)} sources finished")


if __name__ == "__main__":
    main()
