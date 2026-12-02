"""analyze.py CAPTURE [FROM_HH:MM:SS] [TO_HH:MM:SS]: per proxy attempt in a serial capture with ms stamps (proxy built
with ble_conn_interval/ivlog.hpp): link time, interval at connect, interval updates, discovery time (link up to
'Service discovery complete') and disconnect reasons. No addresses."""

import pathlib
import re
import sys


def ts(line: str) -> float | None:
    m = re.match(r"\[(\d+):(\d+):(\d+)\.(\d+)\]", line)
    return (
        int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3]) + int(m[4]) / 1000 if m else None
    )


lo = sys.argv[2] if len(sys.argv) > 2 else "00:00:00"
hi = sys.argv[3] if len(sys.argv) > 3 else "99:99:99"
cur: dict = {}
keys: dict = {}  # IVLOG address bytes -> slot, bound at the first IVLOG connect after a Connecting line
last = None
stamped = 0


def flush(c: dict, why: str) -> None:
    link = f"{1000 * (c['tc'] - c['t0']):.0f}" if "tc" in c else "-"
    disc = f"{1000 * (c['td'] - c['tc']):.0f}" if "td" in c and "tc" in c else "-"
    print(
        f"{c['ts']} slot{c['slot']} iv={c.get('iv', '-')} upd={','.join(c.get('upd', [])) or '-'} link={link}ms "
        f"disc={disc}ms reasons={','.join(c.get('rs', [])) or '-'} {' '.join(c.get('notes', []))} end={why}"
    )


for line in (
    pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
):
    if not line.startswith("[") or not (lo <= line[1:9] <= hi):
        continue
    t = ts(line)
    if t is None:
        continue
    stamped += 1
    if m := re.search(r"\]: \[(\d)\] 0x\w+ Connecting", line):
        if m[1] in cur:
            flush(cur.pop(m[1]), "next")
        cur[m[1]] = {"t0": t, "slot": m[1], "ts": line[1:13]}
        last = m[1]
        continue
    # route by the slot or peer the line names, so a held link's events stay with it
    slot = last
    if m := re.search(r"\]: \[(\d)\] ", line):
        slot = m[1]
    elif m := re.search(r"IVLOG (connect|update) ([0-9A-F]{2}:[0-9A-F]{2}) ", line):
        if m[1] == "connect" and last in cur and "key" not in cur[last]:
            keys[m[2]] = last
            cur[last]["key"] = m[2]
        slot = keys.get(m[2], last)
    c = cur.get(slot) if slot else None
    if c is None:
        continue
    if m := re.search(r"IVLOG connect \S+ if=\d+ interval=(\d+)", line):
        if "tc" not in c:
            c["tc"] = t
            c["iv"] = m[1]
    elif m := re.search(r"IVLOG update \S+ status=(\d+) interval=(\d+)", line):
        c.setdefault("upd", []).append(
            f"{m[2]}@{1000 * (t - c.get('tc', t)):.0f}"
            + ("" if m[1] == "0" else f"(st{m[1]})")
        )
    elif m := re.search(
        r"DISCONNECT_EVT reason=(0x\w+)|Connect failed, status=(0x\w+)",
        line,
    ):
        c.setdefault("rs", []).append(m[1] or m[2])
    elif "Remote closed during discovery" in line:
        c.setdefault("rs", []).append("remote-closed-in-discovery")
    elif "Link not established" in line:
        c.setdefault("notes", []).append("LISTED")
    elif "MEDIUM attempt did not finish" in line:
        c.setdefault("notes", []).append("UNLISTED")
    elif m := re.search(r"Connection open failed, status=(\d+)", line):
        c.setdefault("notes", []).append(f"open_failed={m[1]}")
    elif "Rejected" in line:
        c.setdefault("notes", []).append("HCI-rejected")
    elif (
        "Service discovery complete" in line or "Discovery finished" in line
    ) and "td" not in c:
        c["td"] = t
for c in cur.values():
    flush(c, "eof")
if not stamped:
    sys.exit(
        "no lines with millisecond time stamps in range (capture with serial_capture.py --ms)"
    )
if last is None:
    sys.exit("no 'Connecting' lines in range (wrong capture, or log level above INFO)")
