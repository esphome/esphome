"""wifidrv.py PORT OUT --secrets FILE [--rounds N | --sweep a,b,c --reps N | --inject N]: Improv serial Wi-Fi
failure timing flow in one boot of a freshly erased board.

Prints one RESULT line per step: label, outcome (error/provisioned/none), seconds from WIFI_SETTINGS to the reply,
and for failures on a connected device the seconds until the device logged CONNSTATE 1 again. The raw stream (with
credentials) goes to OUT, and OUT.ts gets each log line with its host time."""

import argparse
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "improv"))
from improvcli import Dev, frame, load_wifi_secrets  # noqa: E402

WIFI_SETTINGS, GET_STATE, GET_NETS = 1, 2, 4
BOGUS = "improv-no-such-network"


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

        def w(b: bytes) -> int:
            self.raw.extend(b)
            data = self.part + b
            lines = data.split(b"\n")
            self.part = lines.pop()
            now = time.time() - d.t0
            for ln in lines:
                if b"IMPROV" in ln or b"Byte: 0x" in ln:
                    continue
                self.ts.write(
                    f"{now:8.2f} " + ln.decode("utf-8", "replace").rstrip("\r") + "\n"
                )
            self.ts.flush()
            return orig(b)

        d.log.write = w

    def mark(self, text: str) -> None:
        line = f"\n### HOST {time.time() - self.d.t0:8.2f} {text}\n"
        print(line.strip(), flush=True)
        self.d.log.write(line.encode())
        self.d.log.flush()

    def send(self, cmd: int, data: bytes = b"") -> None:
        self.d.ser.write(frame(cmd, data))
        self.d.ser.flush()

    def outcome(self, start: int, timeout: float):
        end = time.time() + timeout
        while time.time() < end:
            self.d.pump(0.1)
            for e in self.d.events[start:]:
                if e[1] == 2 and e[3] and e[2][0] == 3:
                    return "error", e[0]
                if e[1] == 4 and e[3] and e[2][0] == WIFI_SETTINGS:
                    return "provisioned", e[0]
        return "none", None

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
    ):
        self.d.pump(0.3)
        start = len(self.d.events)
        self.mark(f"STEP {label} send")
        t0 = time.time() - self.d.t0
        self.send(WIFI_SETTINGS, payload(ssid, pw))
        early = None
        if replace:
            delay, rssid, rpw = replace
            self.d.pump(delay)
            early = [e for e in self.d.events[start:] if e[1] == 2 and e[2][0] == 3]
            start = len(self.d.events)
            self.mark(f"STEP {label} replace after {delay}s")
            t0 = time.time() - self.d.t0
            self.send(WIFI_SETTINGS, payload(rssid, rpw))
        res, te = self.outcome(start, timeout)
        # ana.py times the outcome from this marker, not from the end marker
        self.mark(f"STEP {label} reply {res}")
        dt = None if te is None else te - t0
        ret = None
        if connected and res == "error":
            pos = len(self.raw)
            r = self.wait_raw(b"CONNSTATE 1", pos, back)
            ret = None if r is None else r - te
        print(
            f"RESULT {label} outcome={res} t={'-' if dt is None else f'{dt:.1f}'} "
            f"back={'-' if not connected or res != 'error' else ('never' if ret is None else f'{ret:.1f}')}"
            f"{' early_error' if early else ''}",
            flush=True,
        )
        self.mark(f"STEP {label} end {res}")
        return res, ret

    def state(self, label: str) -> None:
        start = len(self.d.events)
        self.send(GET_STATE)
        self.d.pump(1.5)
        st = [e for e in self.d.events[start:] if e[1] == 1]
        print(f"STATE {label} {[e[2][0] for e in st]}", flush=True)


def main() -> None:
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
    x.state("start")
    start = len(d.events)
    x.mark("STEP scan")
    x.send(GET_NETS)
    end = time.time() + 15
    while time.time() < end:
        d.pump(0.2)
        if any(
            e[1] == 4 and e[2][0] == GET_NETS and e[2][1] == 0 for e in d.events[start:]
        ):
            break
    n = sum(1 for e in d.events[start:] if e[1] == 4 and e[2][0] == GET_NETS)
    print(f"SCAN frames {n}", flush=True)

    def reprovision_if_needed(lbl: str, res, back) -> None:
        if res == "error" and back is None:
            x.provision(f"{lbl}-reprov", ssid, pw, connected=False)

    if args.inject:
        for r in range(args.inject):
            x.provision(f"inject-{r}", ssid, pw, timeout=100)
            x.d.pump(3)
        x.state("end")
        print(f"BOOTS {d.boots}", flush=True)
        return
    if args.sweep:
        x.provision("sweep-initial", ssid, pw)
        for r in range(args.reps):
            for delay in [float(v) for v in args.sweep.split(",")]:
                x.provision(
                    f"sweep-{r}-{delay}",
                    ssid,
                    bad,
                    replace=(delay, ssid, pw),
                    timeout=60,
                )
                x.d.pump(3)
        x.state("end")
        print(f"BOOTS {d.boots}", flush=True)
        return
    R = args.rounds
    for i in range(R):
        x.provision(f"fresh-badpw-{i}", ssid, bad)
    for i in range(R):
        x.provision(f"fresh-nossid-{i}", BOGUS, pw)
    x.provision("fresh-replace-1.0", ssid, bad, replace=(1.0, ssid, pw))
    x.state("after-fresh")
    for i in range(R):
        res, back = x.provision(f"conn-badpw-{i}", ssid, bad, connected=True)
        reprovision_if_needed(f"conn-badpw-{i}", res, back)
    for i in range(R):
        res, back = x.provision(f"conn-nossid-{i}", BOGUS, pw, connected=True)
        reprovision_if_needed(f"conn-nossid-{i}", res, back)
    for delay in (0.3, 2.5):
        x.provision(f"conn-replace-{delay}", ssid, bad, replace=(delay, ssid, pw))
    x.provision("conn-same", ssid, pw)
    x.state("end")
    d.pump(3)
    print(f"BOOTS {d.boots}", flush=True)


if __name__ == "__main__":
    main()
