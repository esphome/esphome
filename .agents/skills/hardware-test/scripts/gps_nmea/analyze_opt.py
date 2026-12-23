"""Check the opt-in GPSData fields (millisecond, geoid separation) and GPS::get_age() in a capture.

  analyze_opt.py CAPTURE

Needs a build with `gpsdump: opt: true`: the D line format (`... v=XXXX ms=N geoid=X gs=Y`) and its 500 ms A lines
(`loc= sat= time= geo= date=`). Per fix epoch with an expected `ms` or `geoid`, the last D line of the same GPS second
before the next feed is compared. `bad N ...` feeds report whether a marker value (alt >= 6999, sats >= 50, speed >= 699)
reached the parser. For the age scenario the location age in each A line is compared with the time since the last
fix feed written by the host. Exits 1 on an unexpected epoch, a bad line that got through, age feeds without A lines,
a location age more than 1.5 s from the host time (or a satellites age over 1.5 s during no-fix GGA), or a capture
without its `[feed] done` line.
"""

from __future__ import annotations

from pathlib import Path
import re
import sys

from analyze import D_RE, EXP_RE, FEED_RE, feed_done, parse_exp

STAMP = re.compile(r"^\[(\d\d):(\d\d):(\d\d)(?:\.(\d{3}))?\]")
A_RE = re.compile(
    r"\[A(?::\d+)?\]: loc=(\d+) sat=(\d+) time=(\d+) geo=(\d+) date=(\d+)"
)
NEVER = 4294967295
AGE_SLACK_MS = 1500  # 500 ms A line period plus serial latency


def ts(m: re.Match) -> float:
    return (
        int(m.group(1)) * 3600
        + int(m.group(2)) * 60
        + int(m.group(3))
        + int(m.group(4) or 0) / 1000
    )


def main() -> None:
    lines = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
    feed = None
    exp = None
    last_d = None
    results = {"ms": [0, 0, []], "geoid": [0, 0, []]}
    bad = {}
    last_fix_feed = None
    age_rows = []
    prev_geoid = None
    age_feeds = 0

    def close():
        nonlocal prev_geoid
        if exp is None:
            return
        d = last_d
        if "ms" in exp:
            r = results["ms"]
            r[0] += 1
            if (
                d
                and d[0] == exp["t"]
                and d[10] is not None
                and int(d[10]) == int(exp["ms"])
            ):
                r[1] += 1
            else:
                r[2].append(
                    (feed, exp["ms"], d[10] if d else None, d[0] if d else None)
                )
        if "geoid" in exp:
            r = results["geoid"]
            r[0] += 1
            want = exp["geoid"]
            ok = False
            if d and d[0] == exp["t"] and d[11] is not None:
                # gs is nan unless has(GPS_FIELD_GEOID_SEPARATION); its bit moves from 8 to 10 in esphome#23293
                has = d[12] != "nan"
                e3 = round(float(d[11]) * 1000)
                if want == "none":
                    ok = not has
                elif want == "keep":
                    ok = has and e3 == prev_geoid
                else:
                    ok = (
                        has
                        and e3 == int(want)
                        and abs(float(d[12]) - int(want) / 1000)
                        < 1e-6 * max(1, abs(int(want)) / 1000)
                    )
                if has:
                    prev_geoid = e3
            if ok:
                r[1] += 1
            else:
                r[2].append((feed, want, d[11:13] if d else None, d[9] if d else None))

    for line in lines:
        st = STAMP.match(line)
        now = ts(st) if st else None
        if m := FEED_RE.search(line):
            label = m.group(1)
            if label.startswith("done"):
                continue
            close()
            feed, exp, last_d = label, None, None
            if label.startswith("bad "):
                bad[label] = []
            age_feeds += label.startswith("age")
            if label.startswith(("age-fix", "age-refix")):
                last_fix_feed = now
            continue
        if m := EXP_RE.search(line):
            exp = parse_exp(m.group(1))
            continue
        if m := D_RE.search(line):
            last_d = m.groups()
            if feed and feed.startswith("bad "):
                alt, kn, sat = float(last_d[4]), float(last_d[5]), int(last_d[7])
                if alt >= 6999 or sat >= 50 or kn >= 699:
                    bad[feed].append("took")
            continue
        if (m := A_RE.search(line)) and now is not None:
            loc, sat = int(m.group(1)), int(m.group(2))
            host = None if last_fix_feed is None else (now - last_fix_feed) * 1000
            age_rows.append((line[1:13], feed, loc, sat, host))
    close()
    for k, (n, ok, bad_rows) in results.items():
        if n:
            print(f"{k}: {ok} of {n} epochs as expected")
            for b in bad_rows[:12]:
                print("   ", b)
    if bad:
        print(
            "bad lines:", sum(1 for v in bad.values() if not v), "dropped of", len(bad)
        )
        for k, v in bad.items():
            print(f"   {'TOOK' if v else 'dropped'}  {k}")
    if age_rows:
        never_loc = sum(1 for r in age_rows if r[2] == NEVER)
        print(f"A lines {len(age_rows)}; location age never set in {never_loc}")
        diffs = [r[2] - r[4] for r in age_rows if r[2] != NEVER and r[4] is not None]
        if diffs:
            print(
                f"location age minus host time since the fix feed: min {min(diffs):.0f} ms, max {max(diffs):.0f} ms"
            )
        nofix = [r for r in age_rows if r[1] and r[1].startswith("age-nofix")]
        if nofix:
            print(
                f"during no-fix GGA: location age {min(r[2] for r in nofix)} to {max(r[2] for r in nofix)} ms, "
                f"satellites age {min(r[3] for r in nofix)} to {max(r[3] for r in nofix)} ms"
            )
        refix = [r for r in age_rows if r[1] and r[1].startswith("age-refix")]
        if refix:
            print(
                f"after the fix returns: location age {min(r[2] for r in refix)} to {max(r[2] for r in refix)} ms"
            )
    elif age_feeds:
        print("no A lines: build with `gpsdump: opt: true`")
    # location age tracks the host time since the last fix feed (no reset on no-fix GGA), satellites stay fresh
    age_bad = [
        r
        for r in age_rows
        if r[4] is not None
        and (
            (r[2] == NEVER and r[4] > AGE_SLACK_MS)
            or (r[2] != NEVER and abs(r[2] - r[4]) > AGE_SLACK_MS)
            or (r[1] and r[1].startswith("age-nofix") and r[3] > AGE_SLACK_MS)
        )
    ]
    for b in age_bad[:12]:
        print("   age off", b)
    if (
        any(r[2] for r in results.values())
        or any(bad.values())
        or (age_feeds and not age_rows)
        or age_bad
        or not feed_done(lines)
    ):
        print("FAIL")
        sys.exit(1)


if __name__ == "__main__":
    main()
