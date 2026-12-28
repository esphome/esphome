"""Multi-session /events reader: timestamps and stores every event of each session, then checks them against each other.

usage: sse_multi.py HOST SECONDS --out PREFIX [--sessions N] [--start S0,S1,..] [--stall IDX:FROM:TO
                    --stall-expect resume|close] [--rcvbuf IDX:BYTES] [--late-joins K --late-len S]
                    [--max-silence S] [--min-during-ratio R] [--expect-counters N]

Each session is a raw TCP connection to /events (chunked or raw body). Events go to PREFIX-sN.jsonl
({"t", "event", "data"}). A `state` event with `domain` is a listing (detail_all) entry, one without is a bare state.
Entities whose value is a counter (sensors publishing n++, text sensors "n:...") are checked for:
- listing first: no bare state before the session's last listing entry;
- per entity order: no value goes backwards; gaps (missing n) and repeats (by design, see the recipe) are counted;
- a bare state of a counter entity whose value is not a counter (a corrupted value) fails the session;
- across sessions: over each entity's common value range, the same values, the same bytes per value, and the same
  interleaving of all entities (order_equal). Byte compares are counted per entity; an entity with none fails when
  its value ranges in the healthy sessions do not overlap at all and each saw at least 3 values (coalescing cannot
  do that), and only prints a WARN otherwise (coalescing can drop every shared value of a slow entity);
- rate: bare states per second, and per window when a session is stalled; a healthy session whose rate during the
  stall falls below --min-during-ratio (default 0.25) of its rate before it fails, unless the rate before is under
  1 event/s (too low to judge, a WARN says so);
- silent tail: a session (other than a stalled one expected to close) where any counter entity's last bare state is
  more than --max-silence seconds (default 5) before its end fails, so a stream or entity that stopped does not pass.
- every listed counter entity must get a bare state in each full session (late joiners excepted), and all full
  sessions must see the same counter entities; with --expect-counters N each full session must see at least N.
--stall IDX:FROM:TO stops reading session IDX between those offsets (seconds from start); give it a small --rcvbuf so
the device's socket fills. --late-joins K opens K extra sessions one after another during the run, each for
--late-len seconds, to check the listing-before-state order on a session joining mid-stream; each payload a late
joiner shares with a healthy session must match it byte for byte.
Prints a JSON summary and writes it to PREFIX-summary.json.
"""

import argparse
import json
import math
import pathlib
import socket
import sys
import threading
import time

ap = argparse.ArgumentParser()
ap.add_argument("host")
ap.add_argument("seconds", type=float)
ap.add_argument("--out", required=True)
ap.add_argument("--sessions", type=int, default=3)
ap.add_argument("--start", default="")
ap.add_argument("--stall", default="")
ap.add_argument("--rcvbuf", action="append", default=[])
ap.add_argument("--late-joins", type=int, default=0)
ap.add_argument("--late-len", type=float, default=8.0)
ap.add_argument("--stall-expect", choices=["resume", "close"])
ap.add_argument("--max-silence", type=float, default=5.0)
ap.add_argument("--min-during-ratio", type=float, default=0.25)
ap.add_argument("--expect-counters", type=int, default=0)
args = ap.parse_args()
if args.stall and not args.stall_expect:
    ap.error("--stall needs --stall-expect resume|close")

REQ = b"GET /events HTTP/1.1\r\nHost: %s\r\nAccept: text/event-stream\r\nConnection: keep-alive\r\n\r\n"
T0 = time.monotonic()


def now():
    return time.monotonic() - T0


class Session(threading.Thread):
    def __init__(self, idx, start, length, rcvbuf=0, stall=None):
        super().__init__(daemon=True)
        self.idx, self.start_at, self.length = idx, start, length
        self.rcvbuf, self.stall = rcvbuf, stall
        self.events = []
        self.end = "?"
        self.t_connect = None
        self.t_end = None
        self.raw = bytearray()

    def run(self):
        while now() < self.start_at:
            time.sleep(0.01)
        deadline = self.start_at + self.length
        s = socket.socket()
        if self.rcvbuf:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, self.rcvbuf)
        s.settimeout(5)
        try:
            s.connect((args.host, 80))
        except OSError as e:
            self.end = f"connect:{e}"
            return
        self.t_connect = now()
        s.sendall(REQ % args.host.encode())
        s.settimeout(0.5)
        buf, body, head, chunked = b"", b"", None, False
        cur_event, cur_data = None, []
        while now() < deadline:
            if self.stall and self.stall[0] <= now() < self.stall[1]:
                time.sleep(0.05)
                continue
            try:
                d = s.recv(65536)
            except TimeoutError:
                continue
            except OSError as e:
                self.end = f"error:{e.__class__.__name__}@{now():.1f}"
                break
            if not d:
                self.end = f"closed@{now():.1f}"
                break
            buf += d
            if head is None:
                i = buf.find(b"\r\n\r\n")
                if i < 0:
                    continue
                head = buf[:i]
                chunked = b"chunked" in head.lower()
                buf = buf[i + 4 :]
            n0 = len(body)
            if chunked:
                while True:
                    i = buf.find(b"\r\n")
                    if i < 0:
                        break
                    try:
                        size = int(buf[:i].split(b";")[0], 16)
                    except ValueError:
                        self.end = f"bad-chunk:{buf[:i][:20]!r}@{now():.1f}"
                        break
                    if len(buf) < i + 2 + size + 2:
                        break
                    body += buf[i + 2 : i + 2 + size]
                    buf = buf[i + 2 + size + 2 :]
                if self.end.startswith("bad-chunk"):
                    break
            else:
                body += buf
                buf = b""
            self.raw += body[n0:]
            while b"\n" in body:
                line, body = body.split(b"\n", 1)
                line = line.rstrip(b"\r")
                if line == b"":
                    if cur_event is not None or cur_data:
                        ev = (cur_event or b"message").decode()
                        self.events.append((now(), ev, b"\n".join(cur_data)))
                    cur_event, cur_data = None, []
                elif line.startswith(b"event:"):
                    cur_event = line[6:].strip()
                elif line.startswith(b"data:"):
                    cur_data.append(
                        line[5:].lstrip(b" ") if line[5:6] == b" " else line[5:]
                    )
        else:
            self.end = "deadline"
        self.t_end = now()
        s.close()


def counter_of(obj):
    v = obj.get("value")
    if isinstance(v, bool) or v is None:
        return None
    if isinstance(v, int):
        return v
    if isinstance(
        v, float
    ):  # the fixture publishes whole numbers; anything else is a corrupted value
        return int(v) if math.isfinite(v) and v.is_integer() else None
    if isinstance(v, str) and ":" in v:
        try:
            return int(v.split(":", 1)[0])
        except ValueError:
            return None
    return None


def analyse(ses):
    r = {
        "idx": ses.idx,
        "end": ses.end,
        "connect": ses.t_connect,
        "events": len(ses.events),
    }
    detail, bare, other, bad = 0, [], {}, 0
    last_detail_i, first_bare_i = -1, None
    listed = set()
    for i, (t, ev, data) in enumerate(ses.events):
        if ev != "state":
            other[ev] = other.get(ev, 0) + 1
            continue
        try:
            obj = json.loads(data)
        except ValueError:
            bad += 1
            continue
        if "domain" in obj:
            detail += 1
            last_detail_i = i
            if counter_of(obj) is not None:
                listed.add(obj["id"])
        else:
            if first_bare_i is None:
                first_bare_i = i
            bare.append((t, obj["id"], counter_of(obj), data))
    r.update(detail=detail, bare=len(bare), invalid_json=bad, other=other)
    # a listed counter entity with no bare state at all (Mid or Big lost on the large JSON path, for example)
    r["never_updated"] = sorted(
        listed - {eid for _t, eid, n, _d in bare if n is not None}
    )
    r["counters"] = sorted(listed | {eid for _t, eid, n, _d in bare if n is not None})
    # every counter entity is in the listing sent at connect; live updates must not stand in for it
    r["unlisted"] = sorted(set(r["counters"]) - listed)
    # a counter entity's state that no longer parses as a counter is a corrupted value
    r["corrupt_counter"] = sum(
        1 for _t, eid, n, _d in bare if n is None and eid in r["counters"]
    )
    r["listing_first"] = detail > 0 and (
        first_bare_i is None or last_detail_i < first_bare_i
    )
    r["details_after_first_bare"] = (
        sum(
            1
            for t, ev, d in ses.events[(first_bare_i or 0) :]
            if ev == "state" and b'"domain"' in d
        )
        if first_bare_i is not None
        else 0
    )
    gaps, repeats, back = 0, 0, 0
    per = {}
    for _t, eid, n, _data in bare:
        if n is None:
            continue
        p = per.get(eid)
        if p is not None:
            if n == p:
                repeats += 1
            elif n < p:
                back += 1
            elif n > p + 1:
                gaps += n - p - 1
        per[eid] = n
    r.update(gaps=gaps, repeats=repeats, backwards=back)
    if bare:
        span = bare[-1][0] - bare[0][0]
        r["rate"] = round(len(bare) / span, 2) if span > 0 else None
        last = {eid: t for t, eid, n, _d in bare if n is not None}
        stalest = min(last.values(), default=bare[-1][0])
        r["silent_tail"] = round(ses.t_end - stalest, 1) if ses.t_end else None
    if ses.stall:
        a, b = ses.stall
        r["after_resume"] = sum(1 for x in bare if x[0] >= b)
    return r, bare


def window_rate(bare, a, b):
    n = sum(1 for x in bare if a <= x[0] < b)
    return round(n / (b - a), 2) if b > a else None


def bytemap(bare):
    """(entity, counter) to every payload seen for it, so a matching repeat cannot hide a mismatch."""
    m = {}
    for _t, eid, n, d in bare:
        if n is not None:
            m.setdefault((eid, n), set()).add(d)
    return m


def cross(bares):
    """Compare healthy sessions over each entity's common value range."""
    ranges, per_ses = {}, []
    for bare in bares:
        seen, nvals = {}, {}
        for _t, eid, n, _d in bare:
            if n is None:
                continue
            lo, hi = seen.get(eid, (n, n))
            seen[eid] = (min(lo, n), max(hi, n))
            nvals.setdefault(eid, set()).add(n)
        per_ses.append(nvals)
        for eid, (lo, hi) in seen.items():
            if eid in ranges:
                ranges[eid] = (max(ranges[eid][0], lo), min(ranges[eid][1], hi))
            else:
                ranges[eid] = (lo, hi)
    seqs, bytemaps, missing = [], [], []
    for bare in bares:
        seq = [
            (eid, n)
            for t, eid, n, d in bare
            if n is not None and eid in ranges and ranges[eid][0] <= n <= ranges[eid][1]
        ]
        seqs.append(seq)
        bytemaps.append(bytemap(bare))
        want = sum(hi - lo + 1 for lo, hi in ranges.values() if hi >= lo)
        missing.append(want - len(set(seq)))
    byte_mismatch = 0
    per_entity = dict.fromkeys(ranges, 0)
    # a value coalesced away in one session is allowed; compare it across the sessions that got it
    for k in set().union(*bytemaps):
        vals = [v for m in bytemaps if (v := m.get(k)) is not None]
        if len(vals) >= 2:
            per_entity[k[0]] = per_entity.get(k[0], 0) + 1
            if len(set().union(*vals)) > 1:
                byte_mismatch += 1
    uncompared = sorted(e for e, c in per_entity.items() if not c)
    # disjoint ranges with a few values in every session cannot come from coalescing; checked for every
    # entity, since two agreeing sessions can mark an entity compared while a third diverges
    disjoint = [
        e
        for e in ranges
        if ranges[e][1] < ranges[e][0] and all(len(v.get(e, ())) >= 3 for v in per_ses)
    ]
    big = {
        eid: max(len(d) for t, e2, n, d in bares[0] if e2 == eid)
        for eid in {e for _, e, _, _ in bares[0]}
    }
    return {
        "common_events": len(seqs[0]),
        "missing_in_common_range": missing,
        "order_equal": all(s == seqs[0] for s in seqs),
        "bytes_compared": sum(per_entity.values()),
        "bytes_compared_per_entity": per_entity,
        "uncompared": uncompared,
        "uncompared_disjoint": disjoint,
        "byte_mismatch": byte_mismatch,
        "max_json_len": big,
    }


starts = (
    [float(x) for x in args.start.split(",")] if args.start else [0.0] * args.sessions
)
rcv = {int(a.split(":")[0]): int(a.split(":")[1]) for a in args.rcvbuf}
stall = None
if args.stall:
    i, a, b = args.stall.split(":")
    stall = (int(i), float(a), float(b))
sessions = []
for i in range(args.sessions):
    st = starts[i] if i < len(starts) else 0.0
    sessions.append(
        Session(
            i,
            st,
            args.seconds - st,
            rcv.get(i, 0),
            (stall[1], stall[2]) if stall and stall[0] == i else None,
        )
    )
late = []
if args.late_joins:
    gap = (args.seconds - 5) / args.late_joins
    late = [
        Session(100 + k, 3 + k * gap, min(args.late_len, gap - 0.5))
        for k in range(args.late_joins)
    ]
for s in sessions + late:
    s.start()
for s in sessions + late:
    s.join(args.seconds + 30)

summary = {
    "host_sessions": args.sessions,
    "seconds": args.seconds,
    "sessions": [],
    "late": [],
}
bares = {}
for s in sessions + late:
    with pathlib.Path(f"{args.out}-s{s.idx}.jsonl").open("w", encoding="utf-8") as f:
        f.writelines(
            json.dumps({"t": round(t, 3), "event": ev, "data": d.decode("latin-1")})
            + "\n"
            for t, ev, d in s.events
        )
    with pathlib.Path(f"{args.out}-s{s.idx}.raw").open("wb") as f:
        f.write(s.raw)
    r, bare = analyse(s)
    bares[s.idx] = bare
    (summary["late"] if s.idx >= 100 else summary["sessions"]).append(r)
healthy = [s.idx for s in sessions if not (stall and stall[0] == s.idx)]
if len(healthy) >= 2:
    summary["cross"] = cross([bares[i] for i in healthy])
# a late joiner reads only a few seconds, but every payload it shares with a healthy session must match
healthy_maps = [bytemap(bares[i]) for i in healthy]
for r in summary["late"]:
    lm = bytemap(bares[r["idx"]])
    shared = [k for k in lm if any(k in m for m in healthy_maps)]
    r["bytes_compared"] = len(shared)
    r["byte_mismatch"] = sum(
        len(lm[k].union(*(m.get(k, set()) for m in healthy_maps))) > 1 for k in shared
    )
if stall:
    a, b = stall[1], stall[2]
    summary["stall_window"] = {
        str(i): {
            "before": window_rate(bares[i], max(5, a - 15), a),
            "during": window_rate(bares[i], a, b),
        }
        for i in healthy
    }
    for w in summary["stall_window"].values():
        # below 1 event/s before the stall the ratio says nothing, so it is not checked
        w["slow"] = (
            None
            if (w["before"] or 0) < 1
            else (w["during"] or 0) < args.min_during_ratio * w["before"]
        )
    st_s = sessions[stall[0]]
    sb = bares[stall[0]]
    summary["stalled"] = {
        "end": st_s.end,
        "after_resume": sum(1 for x in sb if x[0] >= b),
        "first_after_resume": next((round(x[0] - b, 2) for x in sb if x[0] >= b), None),
    }
    # The stalled session's view must still be a valid subsequence: no value goes backwards per entity
    last, back = {}, 0
    for _t, eid, n, _d in sb:
        if n is not None:
            back += n < last.get(eid, n)
            last[eid] = n
    summary["stalled"]["backwards"] = back
    # its payloads must match the healthy sessions' for every shared (entity, counter), and on resume
    # at least one payload read after the stall must be among them (it may include data buffered during the stall)
    hb, sm = [bytemap(bares[i]) for i in healthy], bytemap(sb)
    shared = [k for k in sm if any(k in m for m in hb)]
    summary["stalled"]["bytes_compared"] = len(shared)
    post = bytemap([x for x in sb if x[0] >= b])
    summary["stalled"]["compared_after_resume"] = sum(
        any(k in m for m in hb) for k in post
    )
    summary["stalled"]["byte_mismatch"] = sum(
        len(sm[k].union(*(m.get(k, set()) for m in hb))) > 1 for k in shared
    )
with pathlib.Path(f"{args.out}-summary.json").open("w", encoding="utf-8") as f:
    json.dump(summary, f, indent=1)
print(json.dumps(summary, indent=1))
# order and missing values differ where the queue coalesces; bytes and backwards steps must not
rs, st = summary["sessions"] + summary["late"], stall[0] if stall else -1
bad = [r["idx"] for r in rs if r["backwards"] or r["invalid_json"]]
bad += [r["idx"] for r in rs if r["corrupt_counter"]]
bad += [r["idx"] for r in rs if not r["listing_first"]]
bad += [r["idx"] for r in rs if r["unlisted"]]
bad += [r["idx"] for r in summary["late"] if r.get("byte_mismatch")]
bad += [r["idx"] for r in rs if r["end"] != "deadline" and r["idx"] != st]
bad += [r["idx"] for r in rs if not r["bare"] and r["idx"] != st]
# late joiners read for only a few seconds, so only full sessions must see every entity update
bad += [
    r["idx"]
    for r in rs
    if r["never_updated"]
    and (r["idx"] != st or args.stall_expect == "resume")
    and r["idx"] < 100
]
# an entity lost from one full session (listing and states) shows as a different inventory
inv = {r["idx"]: tuple(r["counters"]) for r in rs if r["idx"] != st and r["idx"] < 100}
bad += list(inv) if len(set(inv.values())) > 1 else []
# an entity missing from every session (or the only one) is caught by the expected count
bad += [i for i, c in inv.items() if len(c) < args.expect_counters]
bad += [
    r["idx"]
    for r in rs
    if (r["idx"] != st or args.stall_expect == "resume")
    and (r.get("silent_tail") or 0) > args.max_silence
]
bad += [
    int(i)
    for i, w in summary.get("stall_window", {}).items()
    if not w["during"] or w["slow"]
]
# resume: delivery after the stall; close: the device closed the stalled stream
if args.stall_expect:
    end = sessions[st].end
    # a close before the stall began did not exercise the stuck-stream timeout
    closed = (
        end.startswith(("closed", "error")) and (sessions[st].t_end or 0) >= stall[1]
    )
    resumed = end == "deadline" and summary["stalled"]["compared_after_resume"] > 0
    bad += [] if (resumed if args.stall_expect == "resume" else closed) else [st]
bad += [st] if summary.get("stalled", {}).get("byte_mismatch") else []
cr = summary.get("cross", {})
for e in cr.get("uncompared", []):
    if e not in cr["uncompared_disjoint"]:
        print(f"WARN {args.out}: no byte compare for {e}", file=sys.stderr)
for r in summary["late"]:
    if not r.get(
        "bytes_compared"
    ):  # a short session can lose every shared value to coalescing
        print(
            f"WARN {args.out}: late session {r['idx']} shared no payload with a healthy session",
            file=sys.stderr,
        )
for i, w in summary.get("stall_window", {}).items():
    if w["slow"] is None:
        print(
            f"WARN {args.out}: session {i} rate before the stall {w['before']}/s is too low "
            "to check the rate during it",
            file=sys.stderr,
        )
if (
    bad
    or cr.get("byte_mismatch")
    or (cr and not cr["bytes_compared"])
    or cr.get("uncompared_disjoint")
):
    sys.exit(f"FAIL {args.out}: sessions {bad}, see the summary")
