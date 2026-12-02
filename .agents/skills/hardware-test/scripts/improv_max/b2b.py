"""Back-to-back Improv requests: b2b.py PORT OUT ROUNDS [--baud N] [--keep-dtr] [--settle S]
Per round and per framing (bare, then with a trailing newline after each frame):
  burst: state, device info, scan, state in one write (expect 2 states, 1 info, 1 scan end)
  seq:   the same four, each sent as soon as the previous reply is parsed (no gap)
  bad:   a device info frame with a wrong checksum then a good one in one write (expect invalid_rpc + info)
  unparsed: a frame with a good checksum whose RPC does not parse, then a good one (expect unknown_rpc + info)
Prints only counts (scan entries are counted, never printed) and the HEAP lines the device logs. Exit 0 when every
request was answered, 1 otherwise."""

import argparse
import pathlib
import re
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "improv"))
from improvcli import Dev, frame  # noqa: E402


def main() -> None:
    a = argparse.ArgumentParser()
    a.add_argument("port")
    a.add_argument("out")
    a.add_argument("rounds", type=int)
    a.add_argument("--baud", type=int, default=115200)
    a.add_argument("--keep-dtr", action="store_true")
    a.add_argument("--settle", type=float, default=3)
    o = a.parse_args()
    d = Dev(o.port, o.baud, o.out, o.keep_dtr, "")
    d.show = lambda *args: None  # type: ignore[method-assign]
    d.ser.timeout = 0.005
    raw = bytearray()
    orig = d.log.write

    def tee(b: bytes) -> int:
        raw.extend(b)
        return orig(b)

    d.log.write = tee  # type: ignore[method-assign]
    d.pump(o.settle)
    d.boots = 0  # the boot during the settle is expected
    reopens = d.reopens

    def is_state(e):
        return e[1] == 1 and e[3]

    def is_info(e):
        return e[1] == 4 and e[3] and e[2][0] == 3

    def is_scan_end(e):
        return e[1] == 4 and e[3] and e[2][0] == 4 and e[2][1] == 0

    def is_err(e, code):
        return e[1] == 2 and e[3] and e[2][0] == code

    reqs = [(2, is_state), (3, is_info), (4, is_scan_end), (2, is_state)]
    bad = bytearray(frame(3))
    bad[-1] ^= 0x5A  # wrong checksum
    # checksum good but the RPC inside does not parse (length byte too big)
    body = b"IMPROV" + bytes([1, 3, 2, 3, 5])
    # expected error codes: 1 invalid_rpc, 2 unknown_rpc
    malformed = [
        ("badgood", bytes(bad), 1),
        ("unparsed-good", body + bytes([sum(body) & 0xFF]), 2),
    ]
    tot: dict[str, list[int]] = {}
    sent = 0
    for _ in range(o.rounds):
        for nl in (False, True):
            tail = b"\n" if nl else b""
            key = "nl" if nl else "bare"
            # burst
            j = len(d.events)
            d.ser.write(b"".join(frame(c) + tail for c, _ in reqs))
            sent += 4
            d.pump(1.5)
            ev = d.events[j:]
            got = (
                min(sum(map(is_state, ev)), 2)
                + min(sum(map(is_info, ev)), 1)
                + min(sum(map(is_scan_end, ev)), 1)
            )
            t = tot.setdefault(f"burst-{key}", [0, 0])
            t[0] += got
            t[1] += 4
            # seq: next request as soon as the previous reply is parsed
            t = tot.setdefault(f"seq-{key}", [0, 0])
            for c, pred in reqs:
                j = len(d.events)
                d.ser.write(frame(c) + tail)
                sent += 1
                end = time.time() + 1.5
                ok = False
                while time.time() < end:
                    d.pump(0.002)
                    if any(pred(e) for e in d.events[j:]):
                        ok = True
                        break
                t[0] += ok
                t[1] += 1
            d.pump(0.3)
            # a malformed frame, then a good frame at once
            for name, first, code in malformed:
                j = len(d.events)
                d.ser.write(first + tail + frame(3) + tail)
                sent += 2
                d.pump(1.0)
                ev = d.events[j:]
                t = tot.setdefault(f"{name}-{key}", [0, 0, 0])
                t[0] += any(map(is_info, ev))
                t[1] += 1
                t[2] += any(is_err(e, code) for e in ev)
                d.pump(0.3)
    d.pump(11)
    for k, v in tot.items():
        extra = f" (expected error frames seen {v[2]})" if len(v) == 3 else ""
        print(f"{k}: answered {v[0]}/{v[1]}{extra}")
    heap = re.findall(rb"HEAP(?:0|1| t=\d+) free=\d+", bytes(raw))
    print(f"requests sent {sent}; heap lines: {[h.decode() for h in heap]}")
    bad = sum(1 for e in d.events if not e[3])
    print(
        f"frames={len(d.events)} badframes={bad} setup_lines={d.boots} reopens={d.reopens - reopens}"
    )
    # the malformed-frame cases must also get an error frame back each time
    ok = (
        all(v[0] == v[1] and v[-1] == v[1] for v in tot.values())
        and not bad
        and not d.boots
        and d.reopens == reopens
    )
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
