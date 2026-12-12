"""metrics.py CAP...: key numbers per capture of the speaker idle kit (times in ms, device clock)."""

import pathlib
import re
import sys


def read_lines(cap):
    with pathlib.Path(cap).open(encoding="utf-8", errors="replace") as f:
        return f.readlines()


def parse(lines):
    ph, out = None, {}
    for line in lines:
        if ph and "source error" in line:
            out[ph]["ev"].append("source error")
        m = re.search(r"\[si:\d+\](?:\[\w+\])?: (.*)", line)
        if not m:
            continue
        msg = m.group(1)
        p = re.match(r"PHASE (\S+) t=([\d.]+)", msg)
        if p:
            ph = p.group(1)
            k = 2
            while ph in out:
                ph = f"{p.group(1)}#{k}"
                k += 1
            out[ph] = {"t0": float(p.group(2)), "ev": []}
            continue
        if ph:
            out[ph]["ev"].append(msg)
    return out


def segs(ev):
    r = []
    for e in ev:
        m = re.match(
            r"SEG start=([\d.]+) end=([\d.]+) dur=([\d.]+) peak=(\d+) rms=(\d+) f=(\d+)",
            e,
        )
        if m:
            r.append(tuple(float(x) for x in m.groups()))
    return sorted(r)


def st(ev, name, to=None, frm=None):
    r = []
    for e in ev:
        m = re.match(rf"ST {name} (\S+)->(\S+) t=([\d.]+)", e)
        if (
            m
            and (to is None or m.group(2) == to)
            and (frm is None or m.group(1) == frm)
        ):
            r.append((m.group(1), m.group(2), float(m.group(3))))
    return r


def clicks(ss):
    return [s for s in ss if s[2] < 15 and s[5] > 1500]


def last_t(lst):
    # Last transition of this beep phase, so an early one keeps its negative margin.
    return lst[-1][2] if lst else None


def fmt(v):
    return "-" if v is None else f"{v:+.1f}"


CAPS = {cap: read_lines(cap) for cap in sys.argv[1:]}
PARSED = {cap: parse(lines) for cap, lines in CAPS.items()}
for cap, lines in CAPS.items():
    d = PARSED[cap]
    errs = sum(1 for line in lines if "source error" in line)
    print(f"#### {cap.split('/')[-1]} source_errors={errs}")
    for ph in [k for k in d if k.startswith("beep")]:
        ev = d[ph]["ev"]
        ss = segs(ev)
        ck = clicks(ss)
        ce = ck[-1][1] if ck else None
        row = [f"{ph:12s} click_end={'-' if ce is None else round(ce - d[ph]['t0'])}"]
        for n in ("i2s", "mx_ann", "rs_ann"):
            idle = last_t(st(ev, n, "IDLE")) if ce else None
            stop = last_t(st(ev, n, "STOPPED")) if ce else None
            row.append(
                f"{n}: idle{fmt(None if idle is None else idle - ce)} stopped{fmt(None if stop is None else stop - ce)}"
            )
        starts = len(st(ev, "i2s", "STARTING"))
        row.append(f"i2s_starts={starts}")
        print("  " + " | ".join(row))
    for ph in ("media_two", "rate_change"):
        if ph not in d:
            continue
        ev = d[ph]["ev"]
        ss = segs(ev)
        ck = clicks(ss)
        tones = [s for s in ss if s[2] > 500]
        gap = tones[1][0] - ck[0][1] if len(tones) > 1 and ck else None
        stops = {
            n: len(st(ev, n, "STOPPED")) for n in ("i2s", "mx_a", "rs_media", "router")
        }
        clk = sum(1 for e in ev if e.startswith(("CLK gap", "CLK off")))
        last_ck = ck[-1][1] if ck else None
        fin = {}
        for n in ("i2s", "mx_a", "rs_media", "router"):
            hist = st(ev, n)
            fin[n] = (
                (hist[-1][1], round(hist[-1][2] - last_ck, 1))
                if hist and last_ck
                else None
            )
        print(
            f"  {ph:12s} tones={len(tones)} clicks={len(ck)} gap={fmt(gap)} STOPPED_counts={stops} clk_gaps={clk} final={fin}"
        )
    for aph in ("ann_after_media", "ann_in_tail"):
        if aph not in d:
            continue
        ev = d[aph]["ev"]
        ss = segs(ev)
        t0 = d[aph]["t0"]
        tones = [s for s in ss if s[2] > 500]
        vols = [
            (float(m.group(1)), float(m.group(2)) - t0)
            for e in ev
            for m in [re.match(r"VOL i2s ([\d.]+) t=([\d.]+)", e)]
            if m
        ]
        ck = clicks(ss)
        annck = ck[-1][1] - t0 if ck else None
        mxa = [(a, b, round(c - t0)) for a, b, c in st(ev, "mx_ann")]
        print(
            f"  {aph[:12]:12s} tone peaks={[(int(s[5]), int(s[3])) for s in tones]} media_end->ann_start={fmt(tones[1][0] - ck[0][1] if len(tones) > 1 and ck else None)} vol_i2s={vols} ann_click_end={annck and round(annck)} mx_ann={mxa[-2:]}"
        )
    if "router" in d:
        ev = d["router"]["ev"]
        t0 = d["router"]["t0"]
        ss = segs(ev)
        tones = [(round(s[0] - t0), round(s[1] - t0)) for s in ss if s[2] > 500]
        gaps = [tones[i + 1][0] - tones[i][1] for i in range(len(tones) - 1)]
        rt = [(b, round(c - t0)) for a, b, c in st(ev, "router")]
        print(f"  router       tones={tones} gaps={gaps}")
        print(f"               router_states={rt}")
        # router IDLE after the active output's IDLE (the mixer input it feeds)
        lag = []
        ridle = [c for _a, _b, c in st(ev, "router", "IDLE")]
        oidle = sorted(x[2] for n in ("mx_a", "mx_b") for x in st(ev, n, "IDLE"))
        for i, c in enumerate(ridle):
            # Only output IDLEs of this router cycle; an early router IDLE gives a negative lag.
            lo = ridle[i - 1] if i else float("-inf")
            hi = ridle[i + 1] if i + 1 < len(ridle) else float("inf")
            outs = [t for t in oidle if lo < t < hi]
            before = [t for t in outs if t <= c + 1]
            if outs:
                lag.append(round(c - (max(before) if before else outs[0]), 1))
        print(f"               router_idle_after_output_idle_ms={lag}")
    if "stop" in d:
        ev = d["stop"]["ev"]
        t0 = d["stop"]["t0"]
        ss = segs(ev)
        mp = [
            float(m.group(1)) - t0
            for e in ev
            for m in [re.match(r"MP state=1 t=([\d.]+)", e)]
            if m
        ]
        end = [s[1] - t0 for s in ss]
        fin = {
            n: (st(ev, n) or [("", "-", 0)])[-1][1]
            for n in ("i2s", "mx_a", "rs_media", "router")
        }
        print(
            f"  stop         audio_after_stop={round(end[-1] - mp[0]) if mp and end else '-'} final={fin}"
        )

# gaps phase(s): every click end -> next tone start, plus restarts per speaker
for cap, d in PARSED.items():
    for ph, v in d.items():
        if not ph.startswith("gaps"):
            continue
        ev = v["ev"]
        ss = segs(ev)
        gaps = []
        for i, s in enumerate(ss):
            if s[2] < 15 and s[5] > 1500:
                nxt = [t for t in ss[i + 1 :] if t[2] > 500]
                if nxt:
                    gaps.append(round(nxt[0][0] - s[1]))
        starts = {
            n: len(st(ev, n, "STARTING"))
            + len([x for x in st(ev, n) if x[0] == "STOPPED"])
            for n in ("i2s", "mx_a", "rs_media", "router")
        }
        stops = {
            n: len(st(ev, n, "STOPPED")) for n in ("i2s", "mx_a", "rs_media", "router")
        }
        clk = sum(1 for e in ev if e.startswith("CLK"))
        print(
            f"#### {cap.split('/')[-1]} {ph} gaps={gaps} stopped={stops} clk={clk} errors={sum(1 for e in ev if 'error' in e)}"
        )
