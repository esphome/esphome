"""wifidrv.py PORT OUT --secrets FILE [--rounds N | --sweep a,b,c --reps N | --inject N]: Improv serial Wi-Fi
failure timing flow in one boot of a freshly erased board.

Prints one RESULT line per step: label, outcome (error, error-CODE for other Improv errors, provisioned, none),
seconds from WIFI_SETTINGS to the reply, and for failures on a connected device the seconds until the device logged
CONNSTATE 1 again (`before` when it was back before the reply, `stayed` when it never went offline), and for a
replace any reply to the first send that came in before the replace (`early=`). Before each connected-device step the
device is provisioned again if its last CONNSTATE is 0, and the run stops if that fails. Exits 1 when a step got no
reply, a step that must connect did not, a step whose last credentials were right got `error`, an --inject round
logged no fault, a step got another Improv error, or the board rebooted. The raw stream (with credentials) goes to
OUT, and OUT.ts gets each log line with its host time and passwords masked."""

import argparse
import pathlib
import re
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "improv"))
from improvcli import Dev, frame, load_wifi_secrets  # noqa: E402

WIFI_SETTINGS, GET_STATE, GET_NETS = 1, 2, 4
BOGUS = "improv-no-such-network"
PW_RE = re.compile(rb"(Password: |password=).*")


def payload(ssid: str, pw: str) -> bytes:
    s, p = ssid.encode(), pw.encode()
    return bytes([len(s)]) + s + bytes([len(p)]) + p


class Drv:
    def __init__(self, d: Dev) -> None:
        self.d = d
        self.raw = bytearray()
        orig = d.log.write
        ts_path = pathlib.Path(d.log.name + ".ts")
        self.ts = ts_path.open("w", encoding="utf-8", errors="replace")  # noqa: SIM115
        self.part = b""
        self.problems: list[str] = []

        def w(b: bytes) -> int:
            self.raw.extend(b)
            data = self.part + b
            lines = data.split(b"\n")
            self.part = lines.pop()
            now = time.time() - d.t0
            for ln in lines:
                if b"IMPROV" in ln or b"Byte: 0x" in ln:
                    continue
                ln = PW_RE.sub(rb"\1<pw>", ln.rstrip(b"\r"))
                self.ts.write(f"{now:8.2f} " + ln.decode("utf-8", "replace") + "\n")
            self.ts.flush()
            return orig(b)

        d.log.write = w

    def mark(self, text: str) -> None:
        # Let a log line finish first, or a password tail lands after the marker without the prefix PW_RE masks
        end = time.time() + 0.5
        while self.part and time.time() < end:
            self.d.pump(0.05)
        line = f"\n### HOST {time.time() - self.d.t0:8.2f} {text}\n"
        print(line.strip(), flush=True)
        self.d.log.write(line.encode())
        self.d.log.flush()

    def send(self, cmd: int, data: bytes = b"") -> None:
        self.d.ser.write(frame(cmd, data))
        self.d.ser.flush()

    @staticmethod
    def classify(e) -> str | None:
        """Outcome of a valid Improv error or WIFI_SETTINGS reply frame, else None."""
        if e[1] == 2 and e[3] and e[2][0]:
            return "error" if e[2][0] == 3 else f"error-{e[2][0]}"
        if e[1] == 4 and e[3] and e[2][0] == WIFI_SETTINGS:
            return "provisioned"
        return None

    def outcome(self, start: int, timeout: float):
        end = time.time() + timeout
        while time.time() < end:
            self.d.pump(0.1)
            for e in self.d.events[start:]:
                if res := self.classify(e):
                    return res, e[0]
        return "none", None

    def conn_state(self, since: int = 0) -> int:
        """Last CONNSTATE value logged after raw offset `since`, -1 if none."""
        i0 = self.raw.rfind(b"CONNSTATE 0", since)
        i1 = self.raw.rfind(b"CONNSTATE 1", since)
        return -1 if i0 == i1 else int(i1 > i0)

    def wait_raw(self, needle: bytes, since: int, timeout: float) -> float | None:
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.raw[since:]:
                return time.time() - self.d.t0
            self.d.pump(0.1)
        return None

    def provision(
        self,
        label: str,
        ssid: str,
        pw: str,
        timeout: float = 100,
        replace: tuple | None = None,
        connected: bool = False,
        back: float = 75,
        expect_ok: bool = False,
    ):
        self.d.pump(0.3)
        self.mark(f"STEP {label} send")
        start = len(self.d.events)
        pos = len(self.raw)
        t0 = time.time() - self.d.t0
        self.send(WIFI_SETTINGS, payload(ssid, pw))
        early = None
        if replace:
            delay, rssid, rpw = replace
            self.d.pump(delay)
            self.mark(f"STEP {label} replace after {delay}s")
            early = [c for e in self.d.events[start:] if (c := self.classify(e))]
            start = len(self.d.events)
            t0 = time.time() - self.d.t0
            self.send(WIFI_SETTINGS, payload(rssid, rpw))
        res, te = self.outcome(start, timeout)
        # ana.py times the outcome from this marker, not from the end marker
        self.mark(f"STEP {label} reply {res}")
        dt = None if te is None else te - t0
        ret, back_s = None, "-"
        if connected and res == "error":
            seg = self.raw[pos:]
            i0 = seg.rfind(b"CONNSTATE 0")
            if i0 < 0:
                ret, back_s = 0.0, "stayed"
            elif seg.rfind(b"CONNSTATE 1") > i0:
                ret, back_s = 0.0, "before"
            else:
                r = self.wait_raw(b"CONNSTATE 1", pos + i0, back)
                ret = None if r is None else r - te
                back_s = "never" if ret is None else f"{ret:.1f}"
        if res == "none":
            self.problems.append(f"{label}: no reply")
        elif res.startswith("error-"):
            self.problems.append(f"{label}: Improv {res}")
        elif expect_ok and res == "error":
            self.problems.append(f"{label}: right credentials failed")
        print(
            f"RESULT {label} outcome={res} t={'-' if dt is None else f'{dt:.1f}'} "
            f"back={back_s}{' early=' + ','.join(early) if early else ''}",
            flush=True,
        )
        self.mark(f"STEP {label} end {res}")
        return res, ret

    def must_connect(self, label: str, ssid: str, pw: str) -> bool:
        """Provision with the right credentials and check the device logs CONNSTATE 1."""
        res, _ = self.provision(label, ssid, pw)
        self.d.pump(1)
        if res == "provisioned" and self.conn_state() == 1:
            return True
        self.problems.append(f"{label}: not connected ({res})")
        return False

    def ensure_connected(self, label: str, ssid: str, pw: str) -> bool:
        self.d.pump(0.5)
        return self.conn_state() == 1 or self.must_connect(f"{label}-reprov", ssid, pw)

    def state(self, label: str) -> None:
        start = len(self.d.events)
        self.send(GET_STATE)
        self.d.pump(1.5)
        st = [e for e in self.d.events[start:] if e[1] == 1 and e[3]]
        print(f"STATE {label} {[e[2][0] for e in st]}", flush=True)


def main() -> int:
    a = argparse.ArgumentParser()
    a.add_argument("port")
    a.add_argument("out")
    a.add_argument("--secrets", required=True)
    a.add_argument("--settle", type=float, default=12)
    a.add_argument("--rounds", type=int, default=2)
    a.add_argument("--sweep", default="")
    a.add_argument("--reps", type=int, default=2)
    a.add_argument("--inject", type=int, default=0)
    args = a.parse_args()
    ssid, pw = load_wifi_secrets(args.secrets)
    bad = pw[:-1] + ("x" if pw[-1] != "x" else "y")
    d = Dev(args.port, 115200, args.out, False, ssid)
    x = Drv(d)
    d.pump(args.settle)
    boots0, reopens0 = d.boots, d.reopens
    x.state("start")
    start = len(d.events)
    x.mark("STEP scan")
    x.send(GET_NETS)
    end = time.time() + 15
    while time.time() < end:
        d.pump(0.2)
        if any(
            e[1] == 4 and e[3] and e[2][0] == GET_NETS and e[2][1] == 0
            for e in d.events[start:]
        ):
            break
    n = sum(1 for e in d.events[start:] if e[1] == 4 and e[3] and e[2][0] == GET_NETS)
    print(f"SCAN frames {n}", flush=True)
    run(x, args, ssid, pw, bad)
    x.state("end")
    d.pump(3)
    print(f"BOOTS {d.boots}", flush=True)
    if d.boots > boots0 or d.reopens > reopens0:
        x.problems.append(
            f"board reset: boots {d.boots - boots0}, reopens {d.reopens - reopens0}"
        )
    for p in x.problems:
        print(f"PROBLEM {p}", flush=True)
    return 1 if x.problems else 0


def run(x: Drv, args: argparse.Namespace, ssid: str, pw: str, bad: str) -> None:
    if args.inject:
        for r in range(args.inject):
            pos = len(x.raw)
            x.must_connect(f"inject-{r}", ssid, pw)
            x.d.pump(3)
            if b"INJECT first attempt disconnected" not in x.raw[pos:]:
                x.problems.append(
                    f"inject-{r}: no fault injected (inject.yaml missing?)"
                )
        return
    if args.sweep:
        if not x.must_connect("sweep-initial", ssid, pw):
            return
        for r in range(args.reps):
            for delay in [float(v) for v in args.sweep.split(",")]:
                if not x.ensure_connected(f"sweep-{r}-{delay}", ssid, pw):
                    return
                x.provision(
                    f"sweep-{r}-{delay}",
                    ssid,
                    bad,
                    replace=(delay, ssid, pw),
                    timeout=60,
                    expect_ok=True,
                )
                x.d.pump(3)
        return
    R = args.rounds
    for i in range(R):
        x.provision(f"fresh-badpw-{i}", ssid, bad)
    for i in range(R):
        x.provision(f"fresh-nossid-{i}", BOGUS, pw)
    x.provision("fresh-replace-1.0", ssid, bad, replace=(1.0, ssid, pw), expect_ok=True)
    x.state("after-fresh")
    steps = [(f"conn-badpw-{i}", ssid, bad, True, None) for i in range(R)]
    steps += [(f"conn-nossid-{i}", BOGUS, pw, True, None) for i in range(R)]
    steps += [
        (f"conn-replace-{t}", ssid, bad, False, (t, ssid, pw)) for t in (0.3, 2.5)
    ]
    steps.append(("conn-same", ssid, pw, False, None))
    for lbl, s, p, conn, rep in steps:
        if not x.ensure_connected(lbl, ssid, pw):
            return
        x.provision(
            lbl,
            s,
            p,
            connected=conn,
            replace=rep,
            expect_ok=(s, p) == (ssid, pw) or rep is not None,
        )


if __name__ == "__main__":
    sys.exit(main())
