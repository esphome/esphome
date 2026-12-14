"""Capture node A, node B and the Pico together; hold B in reset on every "PHASE hold-b" line.

Usage: python drive.py OUT SECONDS [--a PORT] [--b PORT] [--pico PORT] [--hold PORT] [--no-reset] [--expect TEXT]
Writes OUT-a.txt, OUT-b.txt and OUT-p.txt (millisecond stamps; the Pico's USB CDC port is reopened after a reboot).
Resets B, then A 2 s later, unless --no-reset. On "PHASE hold-b" in A's or the Pico's log, B is held in reset (RTS on,
DTR off) for 4 s from 0.5 s later. --hold keeps that board in reset, off the bus, for the whole run. Exits 1 when a
port fails (holding B included), a capture stays empty, or TEXT never shows up in the Pico's capture.
"""

import argparse
import contextlib
import pathlib
import sys
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import serial_capture  # noqa: E402

FIXED = argparse.Namespace(baud=460800, released=True, reset=False)
TRIGGER = b"PHASE hold-b"


class Watched:
    """File wrapper that flags the hold trigger in what serial_capture writes."""

    def __init__(self, f, flag: threading.Event) -> None:
        self.f, self.flag = f, flag

    def write(self, data: bytes) -> None:
        if TRIGGER in data:
            self.flag.set()
        self.f.write(data)

    def flush(self) -> None:
        self.f.flush()


def run(o: argparse.Namespace, files: dict) -> int:
    end = time.time() + o.seconds
    trigger = threading.Event()
    failed: list[str] = []
    received: dict[str, int] = {}

    def reader(tag: str, s) -> None:
        out = Watched(files[tag], trigger) if tag == "a" else files[tag]
        buf = b""
        try:
            while time.time() < end:
                data = s.read(4096)
                received[tag] = received.get(tag, 0) + len(data)
                *lines, buf = (buf + data).split(b"\n")
                for raw in lines:
                    serial_capture.write_line(out, b"", raw.rstrip(b"\r"), True)
        except OSError as e:  # serial.SerialException included
            failed.append(f"{tag}: {e}")

    def pico() -> None:
        args = argparse.Namespace(
            port=o.pico,
            seconds=o.seconds,
            baud=115200,
            released=False,
            reset=False,
            dtr_after=None,
            ms=True,
        )
        received["p"] = serial_capture.capture(args, Watched(files["p"], trigger))

    hold = serial_capture.open_port(FIXED, o.hold) if o.hold else None
    if hold is not None:
        hold.rts = True
    ports = {
        t: serial_capture.open_port(FIXED, p) for t, p in (("a", o.a), ("b", o.b)) if p
    }
    threads = [threading.Thread(target=reader, args=(t, s)) for t, s in ports.items()]
    if o.pico:
        threads.append(threading.Thread(target=pico))
    for t in threads:
        t.start()

    def holder() -> None:
        while time.time() < end:
            if not trigger.wait(0.05):
                continue
            trigger.clear()
            if "b" not in ports:
                failed.append("PHASE hold-b seen without --b")
                continue
            time.sleep(0.5)
            serial_capture.note(files["b"], "hold B in reset", True)
            try:
                try:
                    ports["b"].dtr = False
                    ports["b"].rts = True
                    time.sleep(4.0)
                finally:
                    ports["b"].rts = False
            except OSError as e:
                failed.append(f"hold b: {e}")
                return
            serial_capture.note(files["b"], "release B", True)

    holding = threading.Thread(target=holder)
    holding.start()
    if not o.no_reset:
        for t in ("b", "a"):
            if t in ports:
                serial_capture.reset_pulse(ports[t])
                time.sleep(2.0)
    for t in threads:
        t.join()
    holding.join()
    for s in ports.values():
        s.close()
    if hold is not None:
        hold.rts = False
        hold.close()
    empty = [t for t in files if not received.get(t)]
    for msg in failed + [f"{t}: nothing received" for t in empty]:
        print(msg, file=sys.stderr)
    return 1 if failed or empty else 0


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("seconds", type=float)
    ap.add_argument("--a")
    ap.add_argument("--b")
    ap.add_argument("--pico")
    ap.add_argument("--hold")
    ap.add_argument("--no-reset", action="store_true")
    ap.add_argument("--expect")
    o = ap.parse_args()
    with contextlib.ExitStack() as stack:
        files = {
            t: stack.enter_context(pathlib.Path(f"{o.out}-{t}.txt").open("wb"))
            for t, p in (("a", o.a), ("b", o.b), ("p", o.pico))
            if p
        }
        code = run(o, files)
    pico_out = pathlib.Path(f"{o.out}-p.txt")
    if o.expect and o.pico and o.expect.encode() not in pico_out.read_bytes():
        print(f"p: no {o.expect!r} line", file=sys.stderr)
        code = 1
    sys.exit(code)


if __name__ == "__main__":
    main()
