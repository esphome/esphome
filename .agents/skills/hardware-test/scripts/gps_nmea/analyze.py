"""Compare a gps capture (nmea_feed.py output) with the expected values.

  analyze.py CAPTURE [--quiet]

Prints, per fix epoch, whether the device's last D line for that GPS second matches the sentence values; the error of
the internal latitude/longitude against the exact decimal (metres); S (sensor) values against float32 of the exact
decimal; bad-input markers that reached the device; T lines; L lines.
"""

from __future__ import annotations

import argparse
from decimal import Decimal
from pathlib import Path
import re
import struct

D_RE = re.compile(
    r"\[D(?::\d+)?\]: t=(\d{6}) d=(\d{6}) lat=(\S+) lon=(\S+) alt=(\S+) kn=(\S+) crs=(\S+) "
    r"sat=(\d+) hdop=(\S+) v=(\w+)"
)
S_RE = re.compile(r"\[S(?::\d+)?\]: (\w+) (\S+)")
EXP_RE = re.compile(r"\[exp\] (.*)")
FEED_RE = re.compile(r"\[feed\] (.*?) bytes=")


def f32(x: float) -> float:
    return struct.unpack("f", struct.pack("f", x))[0]


def ulps(x: float) -> int:
    """Ordered integer of a float32, so the difference of two is their distance in float32 steps."""
    i = struct.unpack("i", struct.pack("f", x))[0]
    return i if i >= 0 else -(i & 0x7FFFFFFF)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("capture")
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()
    lines = Path(a.capture).read_text(encoding="utf-8", errors="replace").splitlines()
    events = []  # ("feed", label) / ("exp", dict) / ("D", tuple) / ("S", name, value) / ("T", text) / ("L", text)
    for line in lines:
        if m := FEED_RE.search(line):
            events.append(("feed", m.group(1)))
        elif m := EXP_RE.search(line):
            events.append(
                (
                    "exp",
                    dict(kv.split("=", 1) for kv in m.group(1).split(" ") if "=" in kv),
                )
            )
        elif m := D_RE.search(line):
            events.append(("D", m.groups()))
        elif m := S_RE.search(line):
            events.append(("S", m.group(1), m.group(2)))
        elif (
            "[T]" in line
            or "[SYNC]" in line
            or "[L]" in line
            or "[W]" in line
            or "[E]" in line
        ):
            events.append(("X", line))

    # match each fix epoch with the last D line of the same second before the next feed
    stats = {
        "epochs": 0,
        "match": 0,
        "lat_err_max_m": 0.0,
        "lon_err_max_m": 0.0,
        "mism": [],
    }
    cur_exp = None
    last_d = None
    markers = []
    sensor_checks = {k: {} for k in ("lat", "lon", "alt", "spd", "crs", "sat", "hdop")}
    last_fix_exp = None
    prev_fix_exp = None

    def close_epoch():
        if cur_exp is None or cur_exp.get("fix") != "1":
            return
        stats["epochs"] += 1
        d = last_d
        if d is None or d[0] != cur_exp["t"]:
            stats["mism"].append(
                (
                    cur_exp.get("t"),
                    cur_exp.get("talker"),
                    cur_exp.get("variant", ""),
                    "no D line for it",
                    d[0] if d else None,
                )
            )
            return
        t, date, lat, lon, alt, kn, crs, sat, hdop, v = d
        lat_err = abs(Decimal(lat) - Decimal(cur_exp["lat"])) * Decimal(111320)
        lon_err = abs(Decimal(lon) - Decimal(cur_exp["lon"])) * Decimal(111320)
        stats["lat_err_max_m"] = max(stats["lat_err_max_m"], float(lat_err))
        stats["lon_err_max_m"] = max(stats["lon_err_max_m"], float(lon_err))
        problems = []
        if lat_err > Decimal("0.02") or lon_err > Decimal("0.02"):
            problems.append(f"pos err {float(lat_err):.3f}/{float(lon_err):.3f} m")
        if abs(Decimal(alt) - Decimal(cur_exp["alt"])) > Decimal("0.0005"):
            problems.append(f"alt {alt} vs {cur_exp['alt']}")
        if abs(Decimal(kn) - Decimal(cur_exp["kn"])) > Decimal("0.0005"):
            problems.append(f"kn {kn} vs {cur_exp['kn']}")
        if abs(Decimal(crs) - Decimal(cur_exp["crs"])) > Decimal("0.005"):
            problems.append(f"crs {crs} vs {cur_exp['crs']}")
        if int(sat) != int(cur_exp["sat"]):
            problems.append(f"sat {sat} vs {cur_exp['sat']}")
        if abs(Decimal(hdop) - Decimal(cur_exp["hdop"])) > Decimal("0.005"):
            problems.append(f"hdop {hdop} vs {cur_exp['hdop']}")
        if date != cur_exp["d"]:
            problems.append(f"date {date} vs {cur_exp['d']}")
        if problems:
            stats["mism"].append(
                (
                    cur_exp["t"],
                    cur_exp["talker"],
                    cur_exp.get("variant", ""),
                    "; ".join(problems),
                )
            )
        else:
            stats["match"] += 1

    for ev in events:
        if ev[0] == "feed":
            if ev[1].startswith("done"):
                continue
            close_epoch()
            cur_exp, last_d = None, None
            if not a.quiet:
                print(f"  -- feed {ev[1]}")
        elif ev[0] == "exp":
            cur_exp = ev[1]
            if cur_exp.get("fix") == "1" and "lat" in cur_exp:
                prev_fix_exp, last_fix_exp = last_fix_exp, cur_exp
        elif ev[0] == "D":
            last_d = ev[1]
            t, date, lat, lon, alt, kn, crs, sat, hdop, v = ev[1]
            if (
                float(alt) >= 6999
                or int(sat) >= 50
                or float(kn) >= 699
                or abs(float(lat)) > 66
            ):
                markers.append(ev[1])
            if not a.quiet:
                print("  D", " ".join(ev[1]))
        elif ev[0] == "S":
            name, val = ev[1], ev[2]
            if not a.quiet:
                print("  S", name, val)
            cands = [e for e in (last_fix_exp, prev_fix_exp) if e]
            key = {
                "lat": "lat",
                "lon": "lon",
                "alt": "alt",
                "spd": "kn",
                "crs": "crs",
                "sat": "sat",
                "hdop": "hdop",
            }[name]
            if not cands or val == "nan":
                continue
            best = None
            for e in cands:
                x = Decimal(str(e[key]))
                if name == "spd":
                    x = x * Decimal("1.852")
                d = abs(ulps(f32(float(x))) - ulps(f32(float(val))))
                best = d if best is None else min(best, d)
            hist = sensor_checks[name]
            hist[min(best, 99)] = hist.get(min(best, 99), 0) + 1
        elif not a.quiet:
            print("  ", ev[1][ev[1].find("[") :][:140] if "[" in ev[1] else ev[1])
    close_epoch()
    print(f"fix epochs {stats['epochs']}, D line matches sentence {stats['match']}")
    print(
        f"max internal position error vs exact decimal: lat {stats['lat_err_max_m']:.4f} m, "
        f"lon {stats['lon_err_max_m']:.4f} m (deg * 111320)"
    )
    for m in stats["mism"]:
        print("  mismatch", m)
    print(
        "sensor state distance from float32(exact), in float32 steps {steps: count} (99 = far):"
    )
    for k, v in sensor_checks.items():
        print(f"  {k}: {dict(sorted(v.items()))}")
    print(f"bad-input markers seen in D lines: {len(markers)}")
    for m in markers:
        print("  marker", " ".join(m))


if __name__ == "__main__":
    main()
