"""tcp_uart multi-client driver for ext/tcpbridge: tcpcli.py HOST [--port P] CMD (reference/recipes/tcp_uart.md)."""

import argparse
from collections.abc import Iterator
import contextlib
import json
import random
import socket
import struct
import sys
import threading
import time

KEYS = ("sent", "ok", "lost", "cross", "late", "dup", "bad", "closed")


def frame(t: str, cid: int, seq: int, f: int) -> bytes:
    b = bytes([ord(t), cid & 0xFF, (seq >> 8) & 0xFF, seq & 0xFF, f & 0xFF])
    x = 0
    for c in b:
        x ^= c
    return b + bytes([x])


class Cli:
    def __init__(self, host: str, port: int, cid: int, timeout: float = 3.0) -> None:
        self.cid = cid
        self.s = socket.create_connection((host, port), timeout=5)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b""
        self.seq = 0
        self.timeout = timeout
        self.st = dict.fromkeys(KEYS, 0) | {"lat": []}

    def close(self, rst: bool = False) -> None:
        if rst:
            self.s.setsockopt(
                socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0)
            )
        self.s.close()

    def _frames(self, deadline: float) -> Iterator[bytes]:
        while True:
            while len(self.buf) >= 6:
                f, self.buf = self.buf[:6], self.buf[6:]
                yield f
            rem = deadline - time.monotonic()
            if rem <= 0:
                return
            self.s.settimeout(rem)
            try:
                d = self.s.recv(256)
            except TimeoutError:
                return
            except OSError:
                self.st["closed"] += 1
                raise
            if not d:
                self.st["closed"] += 1
                raise ConnectionError("closed")
            self.buf += d

    def request(self, f: int = 0, kind: str = "Q") -> float | int | None:
        self.seq = (self.seq + 1) & 0xFFFF
        seq = self.seq
        n = (f & 3) or 1
        t0 = time.monotonic()
        self.st["sent"] += 1
        try:
            return self._exchange(frame(kind, self.cid, seq, f), kind, seq, n, t0)
        except OSError:
            self.st["lost"] += 1
            raise

    def _exchange(
        self, req: bytes, kind: str, seq: int, n: int, t0: float
    ) -> float | int | None:
        self.s.sendall(req)
        want = ord("c") if kind == "C" else ord("A")
        got = 0
        for fr in self._frames(t0 + self.timeout):
            x = 0
            for c in fr[:5]:
                x ^= c
            if x != fr[5] or fr[0] != want:
                self.st["bad"] += 1
                # a byte lost on the wire: resync one byte on
                if x != fr[5] or fr[0] not in b"Ac":
                    self.buf = fr[1:] + self.buf
                continue
            rid, rseq, k = fr[1], (fr[2] << 8) | fr[3], fr[4]
            if rid != self.cid:
                self.st["cross"] += 1
                continue
            if rseq != seq:
                self.st["late"] += 1
                continue
            if kind == "C":
                return k
            if k != got + 1:
                self.st["dup"] += 1
                continue
            got += 1
            if got == n:
                self.st["ok"] += 1
                lat = (time.monotonic() - t0) * 1000
                self.st["lat"].append(lat)
                return lat
        self.st["lost"] += 1
        return None


def pct(v: list[float], p: float) -> float:
    if not v:
        return 0
    v = sorted(v)
    return v[min(len(v) - 1, int(len(v) * p))]


def summary(clis: list[Cli], label: str) -> dict:
    tot = dict.fromkeys(KEYS, 0)
    lat = []
    rows = []
    for c in clis:
        for k in tot:
            tot[k] += c.st[k]
        lat += c.st["lat"]
        rows.append(
            {
                "cid": c.cid,
                **{k: c.st[k] for k in tot},
                "p50": round(pct(c.st["lat"], 0.5)),
                "p95": round(pct(c.st["lat"], 0.95)),
                "max": round(max(c.st["lat"] or [0])),
            }
        )
    out = {
        "label": label,
        "total": tot,
        "p50": round(pct(lat, 0.5)),
        "p95": round(pct(lat, 0.95)),
        "p99": round(pct(lat, 0.99)),
        "max": round(max(lat or [0])),
        "clients": rows,
    }
    print(json.dumps(out))
    return out


def reset(a: argparse.Namespace) -> None:
    c = Cli(a.host, a.port, 99)
    r = c.request(2, kind="C")
    c.close()
    if r != 2:
        sys.exit(f"reset not acknowledged ({r})")
    time.sleep(0.3)


def cmd_reset(a: argparse.Namespace) -> None:
    reset(a)


def strays(clis: list[Cli]) -> None:
    """Fail when a reply frame reached the wrong client, repeated, came late or was corrupt."""
    tot = {k: sum(c.st[k] for c in clis) for k in ("cross", "dup", "late", "bad")}
    if any(tot.values()):
        sys.exit(f"stray reply frames: {tot}")


def warm(clis: list[Cli]) -> None:
    """One request per client before the test; a lost reply here is already a failure."""
    if None in [c.request() for c in clis]:
        sys.exit("a warm-up request got no reply")


def cmd_load(a: argparse.Namespace) -> None:
    if a.reset:
        reset(a)
    clis = [Cli(a.host, a.port, i + 1, a.reply_timeout) for i in range(a.n)]
    end = time.monotonic() + a.dur
    flags = [int(x, 0) for x in a.flags.split(",")]
    failed, held_lost = [], []

    def run(c: Cli) -> None:
        rnd = random.Random(c.cid)
        try:
            while time.monotonic() < end:
                f = rnd.choice(flags)
                dup0 = c.st["dup"]
                # no-hold requests may lose or skip replies, held ones must not
                if (c.request(f) is None or c.st["dup"] > dup0) and not f & 0x10:
                    held_lost.append(c.cid)
                time.sleep(rnd.uniform(a.think_min, a.think_max) / 1000)
        except Exception as e:  # noqa: BLE001
            failed.append(c.cid)
            print(f"client {c.cid} error {e!r}", file=sys.stderr)

    th = [threading.Thread(target=run, args=(c,)) for c in clis]
    for t in th:
        t.start()
    for t in th:
        t.join()
    for c in clis:
        c.close()
    out = summary(clis, f"load n={a.n} dur={a.dur} flags={a.flags}")
    if not out["total"]["sent"] or not out["total"]["ok"]:
        sys.exit("no requests sent or none answered")
    # with turns, cross-talk is a fault even without hold; --cross-ok (turns: false) also skips the hold checks
    if out["total"]["cross"] and not a.cross_ok:
        sys.exit(f"cross-talk: {out['total']['cross']} replies reached another client")
    # with hold, a late reply is a duplicate or follows a lost one
    bad = {k: out["total"][k] for k in ("lost", "dup", "bad", "late")}
    if not a.cross_ok and not any(f & 0x10 for f in flags) and any(bad.values()):
        sys.exit(f"lost, duplicated or bad replies with hold: {bad}")
    if held_lost and not a.cross_ok:
        sys.exit(
            f"held requests lost or repeated replies on clients {sorted(set(held_lost))}"
        )
    if failed:
        sys.exit(f"clients stopped early: {sorted(failed)}")


def alive(c: Cli) -> bool:
    """True if the server has not closed this connection; peeks on a duplicate so reader threads keep their timeout."""
    with c.s.dup() as d:
        d.settimeout(0)
        try:
            return d.recv(1, socket.MSG_PEEK) != b""
        except BlockingIOError:
            return True
        except OSError:
            return False


def cmd_pool2(a: argparse.Namespace) -> None:
    """Holder is the quietest-by-last-io candidate: 4 open, 1 holds a long turn and is otherwise idle longest."""
    cl = [Cli(a.host, a.port, i + 1) for i in range(4)]
    warm(cl)
    res = {}

    def req(c: Cli, f: int = 0) -> None:
        try:
            res[f"c{c.cid}"] = c.request(f)
        except Exception as e:  # noqa: BLE001
            res[f"c{c.cid}"] = repr(e)  # a client the full pool closed

    th = threading.Thread(target=req, args=(cl[0], 0x03 | 0x0C))
    th.start()  # client 1 (oldest traffic) starts a 3 x 400 ms held transaction
    time.sleep(0.1)
    # clients 2..4 send now; their requests wait for the turn
    w = []
    for c in cl[1:]:
        t = threading.Thread(target=req, args=(c,))
        t.start()
        w.append(t)
    time.sleep(0.2)
    c5 = Cli(a.host, a.port, 5)
    time.sleep(0.3)
    print("after 5th connect: alive", [alive(c) for c in cl])
    th.join()
    for t in w:
        t.join()
    print("results", res)
    r5 = c5.request()
    fa = [alive(c) for c in cl]
    print("c5 req ->", r5, "alive", fa, "c5", alive(c5))
    for c in cl + [c5]:
        c.close()
    strays(cl + [c5])
    # the full pool closes exactly one waiting client, never the holder; every survivor and c5 are answered
    unanswered = [
        c.cid
        for c, up in zip(cl, fa, strict=True)
        if up and not isinstance(res.get(f"c{c.cid}"), float)
    ]
    if r5 is None or not fa[0] or fa.count(False) != 1 or unanswered:
        sys.exit(
            f"the full pool closed the holder or not exactly one client, or lost a reply ({unanswered})"
        )


def cmd_allow(a: argparse.Namespace) -> None:
    cl = [Cli(a.host, a.port, i + 1) for i in range(4)]
    warm(cl)
    r = cl[0].request(1, kind="C")
    print("rogue cmd ->", r)
    if r != 1:
        sys.exit("the self-connect did not start (ESP32 only; see the device log)")
    time.sleep(3.5)
    al, reqs = [alive(c) for c in cl], [c.request() for c in cl]
    # 1: the server closed the probe, 2: refused, failed or left open
    probe = cl[0].request(6, kind="C")
    print("alive after rogue", al, "reqs", reqs, "probe", probe)
    for c in cl:
        c.close()
    strays(cl)
    if not all(al) or None in reqs:
        sys.exit("client dropped or reply lost")
    if probe != 1:
        sys.exit(
            f"the allow list did not reject the self-connect (probe result {probe})"
        )


def cmd_timeout(a: argparse.Namespace) -> None:
    """timeout 8 s: an idle client closes; a holder silent for 10 s and a client whose request waits stay open."""
    idle = Cli(a.host, a.port, 1)
    holder = Cli(a.host, a.port, 2, timeout=15)
    waiter = Cli(a.host, a.port, 3, timeout=15)
    warm([idle, holder, waiter])
    res = {}
    t0 = time.monotonic()

    def go(k: str, c: Cli, f: int = 0, kind: str = "Q") -> None:
        try:
            res[k] = (c.request(f, kind=kind), round(time.monotonic() - t0, 2))
        except Exception as e:  # noqa: BLE001
            res[k] = (None, repr(e))  # the idle timeout closed a client it must keep

    th = threading.Thread(target=go, args=("h", holder, 3, "C"))
    th.start()
    time.sleep(0.5)
    tw = threading.Thread(target=go, args=("w", waiter))
    tw.start()
    time.sleep(9.0)
    al = [alive(c) for c in (idle, holder, waiter)]
    print(f"t={time.monotonic() - t0:.1f} s: idle, holder, waiter alive {al}")
    th.join()
    tw.join()
    print("holder (reply, t)", res.get("h"), "waiter (lat ms, t)", res.get("w"))
    time.sleep(9.5)
    quiet = [alive(holder), alive(waiter)]
    print(
        f"t={time.monotonic() - t0:.1f} s after 9.5 s quiet: holder, waiter alive {quiet}"
    )
    for c in (idle, holder, waiter):
        c.close()
    strays([idle, holder, waiter])
    if al != [False, True, True] or any(res.get(k, (None,))[0] is None for k in "hw"):
        sys.exit("idle client open, or the holder or waiter closed or unanswered")
    if any(quiet):
        sys.exit(
            "the idle timeout did not close the holder or waiter after their turns"
        )


def cmd_stopread(a: argparse.Namespace) -> None:
    """Bridge stops reading and reboots in 3 s; meanwhile this client sends 2.5 KB that stay partly unread."""
    c = Cli(a.host, a.port, 7)
    warm([c])
    c.s.sendall(frame("C", 7, 1, 4))
    time.sleep(0.3)
    c.s.settimeout(2)
    try:
        c.s.sendall(b"z" * 2500)
    except TimeoutError:
        print("send timed out: the receive window is full")
    except OSError as e:
        sys.exit(
            f"the unread bytes were not sent, the connection was already gone: {e!r}"
        )
    time.sleep(6)
    up = alive(c)
    print("stopread done; client alive", up)
    c.close()
    if up:
        sys.exit(
            "no FIN or RST on the first connection: STOPREAD did not reboot the device, or it crashed "
            "before closing; check the serial log"
        )
    # the device must come back; the serial log tells a clean reboot from Exception 9/28/3
    for _ in range(30):
        with contextlib.suppress(OSError):
            c = Cli(a.host, a.port, 7)
            r = c.request()
            c.close()
            if r is not None:
                print(
                    "device answers after the reboot; check the serial log for an Exception"
                )
                return
        time.sleep(1)
    sys.exit("no answer in 30 tries after the reboot")


def cmd_churn(a: argparse.Namespace) -> None:
    ok = fail = 0
    t0 = time.monotonic()
    seen = []
    for i in range(a.count):
        c = None
        try:
            c = Cli(a.host, a.port, (i % 200) + 1, timeout=2)
            seen.append(c)
            if i % 3 != 2:
                r = c.request()
                ok += r is not None
                fail += r is None
        except Exception as e:  # noqa: BLE001
            fail += 1
            print("churn err", i, repr(e), file=sys.stderr)
            time.sleep(0.2)
        finally:
            if c is not None:  # keep the FIN/RST pattern on the error path too
                with contextlib.suppress(OSError):
                    c.close(rst=(i % 2 == 0))
    print(
        json.dumps(
            {
                "label": "churn",
                "count": a.count,
                "ok": ok,
                "fail": fail,
                "secs": round(time.monotonic() - t0, 1),
            }
        )
    )
    strays(seen)
    if fail or not ok:
        sys.exit(f"{fail} churn connects or requests failed, {ok} answered")


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("host")
    p.add_argument("--port", type=int, default=8899)
    sub = p.add_subparsers(dest="cmd", required=True)
    ld = sub.add_parser("load")
    ld.add_argument("--n", type=int, default=4)
    ld.add_argument("--dur", type=float, default=60)
    ld.add_argument("--flags", default="1,2,3,5,6")
    ld.add_argument("--think-min", type=float, default=0)
    ld.add_argument("--think-max", type=float, default=30)
    ld.add_argument("--reply-timeout", type=float, default=3)
    ld.add_argument("--reset", action="store_true")
    ld.add_argument("--cross-ok", action="store_true")
    sub.add_parser("reset")
    sub.add_parser("pool2")
    sub.add_parser("allow")
    sub.add_parser("stopread")
    sub.add_parser("timeout")
    c = sub.add_parser("churn")
    c.add_argument("--count", type=int, default=300)
    a = p.parse_args()
    globals()["cmd_" + a.cmd](a)


if __name__ == "__main__":
    main()
