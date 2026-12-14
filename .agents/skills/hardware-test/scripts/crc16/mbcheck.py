"""mbcheck.py NAME: match the device's published modbus values (NAME-api.txt) to mbsim responses (NAME-mb.jsonl)."""

import datetime as dt
import json
from pathlib import Path
import re
import struct
import sys

n = sys.argv[1]
resp = [
    json.loads(x)
    for x in Path(f"{n}-mb.jsonl").read_text(encoding="utf-8").splitlines()
]
reqbad = sum(r["ev"] == "req_bad_crc" for r in resp)
resp = [r for r in resp if r["ev"] == "resp"]


def count_kinds(rs: list[dict]) -> dict[str, int]:
    return {k: sum(r["kind"] == k for r in rs) for k in ("good", "bad_crc", "bad_data")}


kinds = count_kinds(resp)
# published value -> response kind
val_kind = {}
for r in resp:
    if r["fc"] == 3:
        val_kind[("H0", r["vals"][0])] = (r["kind"], r["seq"])
        val_kind[("H1", r["vals"][1])] = (r["kind"], r["seq"])
    else:
        # on_raw_value passes a float, so a U_DWORD arrives rounded to float32
        v = struct.unpack(
            "<f", struct.pack("<f", float((r["vals"][0] << 16) | r["vals"][1]))
        )[0]
        val_kind[("I10", int(v))] = (r["kind"], r["seq"])
api = Path(f"{n}-api.txt").read_text(encoding="utf-8", errors="replace")
# only responses sent while the API log was attached (plus 3 s for delivery lag at the end)
ts = re.findall(r"^\[(\d\d):(\d\d):(\d\d)\.(\d+)\]", api, re.MULTILINE)
if not ts:
    sys.exit(f"{n}: no timestamped lines in {n}-api.txt")
if not resp:
    sys.exit(f"{n}: no modbus responses in {n}-mb.jsonl")
# the log stamps are local time
LOCAL = dt.datetime.now().astimezone().tzinfo
day = dt.datetime.fromtimestamp(resp[0]["t"], tz=LOCAL).date()


def ep(t: tuple) -> float:
    h, m, s_, ms = t
    return (
        dt.datetime(
            day.year, day.month, day.day, int(h), int(m), int(s_), tzinfo=LOCAL
        ).timestamp()
        + int(ms) / 1000
    )


t0, t1 = ep(ts[0]), ep(ts[-1]) - 3
if t1 < t0:  # the run crossed local midnight
    t1 += 86400
win = [r for r in resp if t0 < r["t"] < t1]
wk = count_kinds(win)
pub = [(m[1], int(m[2])) for m in re.finditer(r"\[mbt[^\]]*\]: (H0|H1|I10) (\d+)", api)]
got = {"good": 0, "bad_crc": 0, "bad_data": 0, "unknown": 0}
seen = set()
seen_pub = set()  # (entity, seq): every sensor of a response must publish
for p in pub:
    k, sq = val_kind.get(p, ("unknown", p))
    seen_pub.add((p[0], sq))
    if sq not in seen:
        seen.add(sq)
        got[k] += 1
missing = sorted(
    {
        r["seq"]
        for r in win
        if r["kind"] == "good"
        for e in (("H0", "H1") if r["fc"] == 3 else ("I10",))
        if (e, r["seq"]) not in seen_pub
    }
)
print(f"{n}: good responses in window not published: {len(missing)} {missing[:10]}")
pf = len(re.findall(r"parse failed", api))
resets = len(re.findall(r"Reset Reason|rst cause|Exception|Fatal", api))
print(
    f"{n}: in log window sent good={wk['good']} bad_crc={wk['bad_crc']} bad_data={wk['bad_data']} | "
    f"total requests={len(resp)} req_bad_crc={reqbad} sent good={kinds['good']} bad_crc={kinds['bad_crc']} "
    f"bad_data={kinds['bad_data']} | responses published: good={got['good']} bad_crc={got['bad_crc']} "
    f"bad_data={got['bad_data']} unknown={got['unknown']} | 'parse failed'={pf} | crash/reset lines={resets}"
)
