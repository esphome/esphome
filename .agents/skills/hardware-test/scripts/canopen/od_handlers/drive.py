"""Capture node A and node B, reset B then A, and hold B in reset for 4 s after every "PHASE hold-b" line from A.

Usage: python drive.py PORT_A PORT_B OUTPREFIX SECONDS [--off PORT] [--baud 460800]
Writes OUTPREFIX-a.txt, OUTPREFIX-b.txt and OUTPREFIX-events.txt. --off holds another devkit in reset for the whole
run, so it stays off the bus (only its port is opened). On a USB-UART devkit RTS drives EN, so RTS on with DTR off
holds the board in reset. A full run takes about 45 s; give SECONDS 60 or more. Exits 1 when a port failed, no hold
happened or A never logged `PHASE done`; the results are the CHK and PHASE lines.
"""

import argparse
import contextlib
import pathlib
import sys
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
import serial_capture  # noqa: E402

HOLD_AFTER, HOLD_FOR = 0.5, 4.0


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("port_a")
    parser.add_argument("port_b")
    parser.add_argument("out")
    parser.add_argument("seconds", type=float)
    parser.add_argument("--off")
    parser.add_argument("--baud", type=int, default=460800)
    args = parser.parse_args()
    port_args = argparse.Namespace(baud=args.baud, released=True, reset=True)
    end = time.time() + args.seconds
    holds: list[float] = []
    done: list[bool] = []
    failed: list[str] = []
    off = sa = sb = None
    n_held = 0
    stop = threading.Event()
    threads: list[threading.Thread] = []
    with (
        pathlib.Path(args.out + "-a.txt").open("wb") as fa,
        pathlib.Path(args.out + "-b.txt").open("wb") as fb,
        pathlib.Path(args.out + "-events.txt").open("wb") as fe,
    ):

        def event(msg: str) -> None:
            serial_capture.note(fe, msg, True)
            print(msg, flush=True)

        def reader(s, f, watch: bool) -> None:
            buf = b""
            try:
                while time.time() < end and not stop.is_set():
                    *lines, buf = (buf + s.read(4096)).split(b"\n")
                    for raw in lines:
                        serial_capture.write_line(f, b"", raw.rstrip(b"\r"), True)
                        if watch and b"PHASE hold-b" in raw:
                            holds.append(time.time())
                        if watch and b"PHASE done" in raw:
                            done.append(True)
            except OSError as e:  # serial.SerialException included
                failed.append(s.port)
                event(f"reader on {s.port} failed: {e}")
            finally:
                if buf:
                    serial_capture.write_line(f, b"[partial]", buf, True)

        # Release the resets and close the ports on every exit, an error or Ctrl-C included
        try:
            if args.off:
                off = serial_capture.open_port(
                    argparse.Namespace(baud=115200, released=True, reset=False),
                    args.off,
                )
                off.rts = True
            event("reset B")
            sb = serial_capture.open_port(port_args, args.port_b)
            threads.append(threading.Thread(target=reader, args=(sb, fb, False)))
            threads[0].start()
            time.sleep(2.0)
            event("reset A")
            sa = serial_capture.open_port(port_args, args.port_a)
            threads.append(threading.Thread(target=reader, args=(sa, fa, True)))
            threads[1].start()
            while time.time() < end - HOLD_AFTER - HOLD_FOR:
                if not holds:
                    time.sleep(0.05)
                    continue
                holds.pop(0)
                time.sleep(HOLD_AFTER)
                event("hold B in reset (EN low)")
                sb.dtr = False
                sb.rts = True
                time.sleep(HOLD_FOR)
                sb.rts = False
                event("release B")
                n_held += 1
            for t in threads:
                t.join()
        finally:
            stop.set()
            for t in threads:
                t.join()
            # one port that fails to release must not leave the others held or open
            for p in (sb, off):
                if p is not None:
                    with contextlib.suppress(OSError):
                        p.rts = False
            for p in (sa, sb, off):
                if p is not None:
                    with contextlib.suppress(OSError):
                        p.close()
        event(
            f"done, B held {n_held} times, PHASE done {'seen' if done else 'missing'}"
        )
    sys.exit(0 if n_held and done and not failed else 1)


if __name__ == "__main__":
    main()
