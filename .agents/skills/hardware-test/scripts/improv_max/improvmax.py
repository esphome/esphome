"""Improv serial max-frame client: one boot per round, the largest Wi-Fi settings frame plus a real provision.
usage: improvmax.py PORT OUT --secrets FILE [--reset] [--settle S] [--boot-marker TEXT]
Per round: optional RTS reset, wait for the boot marker, state (must not be provisioned), GET_DEVICE_INFO,
GET_WIFI_NETWORKS, then WIFI_SETTINGS with a 32-character SSID and a 63-character passphrase for a network that does
not exist (109-byte frame; expect ERROR unable_to_connect, never invalid_rpc or silence, and the device log must echo
the SSID intact), then the real network from the secrets file (expect an RPC result carrying a URL) and the state
provisioned. Erase the saved network before the next round (a provisioned board stops the run with exit 1).
Credentials are never printed; the raw stream (which holds them) overwrites OUT. Exit 0 PASS, 1 FAIL, 2 setup."""

import argparse
import os
import pathlib
import random
import string
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "improv"))
from improvcli import (  # noqa: E402
    ERRORS,
    Dev,
    ask,
    frame,
    load_wifi_secrets,
    rpc,
    rpc_strings,
    state,
    strings,
)


def main() -> None:
    a = argparse.ArgumentParser()
    a.add_argument("port")
    a.add_argument("out")
    a.add_argument("--secrets", required=True)
    a.add_argument("--baud", type=int, default=115200)
    a.add_argument(
        "--reset",
        action="store_true",
        help="pulse RTS (EN) with DTR low before the round",
    )
    a.add_argument(
        "--boot-marker", default="HEAP1", help="log text that marks the end of setup()"
    )
    a.add_argument("--settle", type=float, default=8)
    a.add_argument("--skip-real", action="store_true")
    a.add_argument(
        "--sync-burst",
        action="store_true",
        help="send the max frame right after a BURSTSTART line",
    )
    o = a.parse_args()
    ssid, pw = load_wifi_secrets(o.secrets)
    s, w = ssid.encode(), pw.encode()
    d = Dev(o.port, o.baud, o.out, False, ssid)
    if o.reset:
        d.ser.rts = True
        time.sleep(0.15)
        d.ser.rts = False
    t = time.time()
    marker = o.boot_marker.encode()
    # Wait for the boot marker in the raw stream.
    raw = bytearray()
    end = time.time() + 30
    seen_boot = False
    orig_write = d.log.write

    def tee(b: bytes) -> int:
        raw.extend(b)
        return orig_write(b)

    d.log.write = tee  # type: ignore[method-assign]
    while time.time() < end:
        d.pump(0.2)
        if marker in raw:
            seen_boot = True
            break
    print(
        f"boot marker {'seen' if seen_boot else 'NOT seen'} after {time.time() - t:.1f}s"
    )
    boots_at_marker = d.boots
    reopens_at_marker = d.reopens
    d.pump(o.settle)
    ok = seen_boot
    j = len(d.events)
    ok &= ask(d, "state", 2, lambda e: state(e) and e[2][0] != 4)
    if any(state(e) and e[2][0] == 4 for e in d.events[j:]):
        print("board is already provisioned: erase the saved network first")
        print("FAIL")
        sys.exit(1)
    ok &= ask(d, "GET_DEVICE_INFO", 3, rpc(3))
    info = [e for e in d.events[j:] if rpc(3)(e)]
    if info:
        print(f"device info: {strings(rpc_strings(info[-1][2]))}")
    k = len(d.events)
    ok &= ask(
        d, "GET_WIFI_NETWORKS", 4, lambda e: rpc(4)(e) and e[2][1] == 0, timeout=15
    )
    nets = sum(1 for e in d.events[k:] if rpc(4)(e) and e[2][1] > 0)
    print(f"scan entries: {nets}")
    # Largest frame: 32-character SSID, 63-character passphrase.
    tag = "".join(random.choices(string.ascii_uppercase + string.digits, k=6))
    bogus_ssid = ("IMPROVMAX-" + tag + "-" + "x" * 32)[:32].encode()
    bogus_pw = ("pw-" + tag + "-" + "0123456789abcdef" * 4)[:63].encode()
    payload = bytes([len(bogus_ssid)]) + bogus_ssid + bytes([len(bogus_pw)]) + bogus_pw
    print(
        f"max frame: ssid {len(bogus_ssid)} B, passphrase {len(bogus_pw)} B, frame {len(frame(1, payload))} B, "
        f"ssid {bogus_ssid.decode()}"
    )
    gap_env = os.environ.pop("IMPROV_GAP", None) if o.sync_burst else None
    if o.sync_burst:
        # IMPROV_GAP goes before the sync, so the frame still lands inside the burst
        d.pump(float(gap_env or 0))
        end = time.time() + 10
        synced = False
        # a 50 ms read could swallow a whole fast burst, BURSTEND included
        d.ser.timeout = 0
        while not synced and time.time() < end:
            b0 = len(raw)
            while b"BURSTSTART" not in raw[b0:] and time.time() < end:
                d.pump(0.005)
            s0 = raw.find(b"BURSTSTART", b0)
            # a burst whose end was read in the same chunk is already over; wait for the next
            synced = s0 >= 0 and b"BURSTEND" not in raw[s0:]
        d.ser.timeout = 0.05
        print(f"burst sync: {'BURSTSTART seen, sending now' if synced else 'NOT seen'}")
        ok &= synced  # without the burst the busy-console check did not run
    m = len(d.events)
    raw_mark = len(raw)
    t1 = time.time()
    got = ask(
        d,
        "max frame (non-existent network)",
        1,
        lambda e: e[1] == 2 and e[3] and e[2][0] == 3,
        timeout=60,
        payload=payload,
    )
    if gap_env is not None:
        os.environ["IMPROV_GAP"] = gap_env
    provisioning = any(state(e) and e[2][0] == 3 for e in d.events[m:])
    echoed = b"Received settings: SSID=" + bogus_ssid + b"," in raw[raw_mark:]
    errs = [
        ERRORS.get(e[2][0], e[2][0])
        for e in d.events[m:]
        if e[1] == 2 and e[3] and e[2][0]
    ]
    print(
        f"max frame: provisioning state seen {provisioning}, SSID echoed intact {echoed}, errors {errs}, "
        f"{time.time() - t1:.1f}s"
    )
    overrun = b"RX OVERRUN" in raw[raw_mark:]
    print(f"max frame: RX OVERRUN logged {overrun}")
    ok &= got and provisioning and echoed and not overrun
    d.pump(2)
    if not o.skip_real:
        creds = bytes([len(s)]) + s + bytes([len(w)]) + w
        r = len(d.events)
        ok &= ask(
            d,
            "provision real network",
            1,
            lambda e: (
                rpc(1)(e)
                and any(x.startswith("http") for x in strings(rpc_strings(e[2])))
            ),
            timeout=60,
            payload=creds,
        )
        res = [e for e in d.events[r:] if rpc(1)(e)]
        if res:
            urls = [
                x.split("&ip_address=")[0] + "&ip_address=<ip>"
                if "ip_address=" in x
                else x
                for x in strings(rpc_strings(res[-1][2]))
            ]
            print(f"provision result URLs: {urls}")
        d.pump(2)
        ok &= ask(d, "state is provisioned", 2, lambda e: state(e) and e[2][0] == 4)
    d.pump(2)
    bad = sum(1 for e in d.events if not e[3])
    reboots = d.boots - boots_at_marker
    print(
        f"frames={len(d.events)} badframes={bad} reopens={d.reopens} extra_setup_lines={reboots} "
        f"loglines={d.loglines}"
    )
    ok = ok and not bad and reboots <= 0 and d.reopens == reopens_at_marker
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
