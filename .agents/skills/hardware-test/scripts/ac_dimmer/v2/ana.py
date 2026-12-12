"""ana.py MODE CAPTURE...: summaries of harness v2 serial captures.

sum    per phase: gate error range, mean and sd, edges over 100 us, missed / doubled half cycles, gate high at the
       crossing, gate off past the next crossing, generator late events; DROP and PLL lines
win    one row per window (programs 10 to 14): PLL, WIN and ERR lines, plus dimmer B's BWIN line
rl     program 13 totals (random served-late edges) and the RLEV events
early  programs 6 and 12: ACQ lines per early pulse event, settle time and missed half cycles
j60    program 10: mean gate offset per window at 75 % and 50 %, early windows counted
Exits 1 when a capture has none of the lines its mode reads.
"""

import math
import pathlib
import re
import sys

KV = re.compile(r"(\w+)=(-?[\d.]+|\w+)")
INT_KV = re.compile(r"(\w+)=(-?\d+)")
ERR = re.compile(
    r"ERR (\w+) phase=(\w+) level=([\d.]+) rise n=(\d+) off=(\d+) min=(-?\d+) max=(-?\d+) mean=(-?[\d.]+) "
    r"sd=([\d.]+) \| fall n=(\d+) off=(\d+) min=(-?\d+) max=(-?\d+) mean=(-?[\d.]+) sd=([\d.]+) \| "
    r"width min=(\d+) max=(\d+) past=(\d+) pastmax=(\d+)"
)
CRASH = re.compile(r"Exception \(|rst cause:|Soft WDT|wdt reset|Guru|abort\(")
empty: list[str] = []  # captures without the lines their mode reads


def text(f: str) -> str:
    # about one line per boot loses its first bytes to 0xFF on UART0, so decode leniently
    return pathlib.Path(f).read_bytes().decode("latin1")


def header(f: str, t: str) -> None:
    # windows with no crossing; arm_fail is cumulative on the device, so report its last value once
    stopped = len(re.findall(r"WIN \w+ phase=\w+ level=[\d.]+ halves=0 ", t))
    arm = re.findall(r"arm_fail=(\d+)", t)
    print(
        "==",
        f,
        "boots",
        t.count("BOOT "),
        "exc",
        len(CRASH.findall(t)),
        "generator stopped windows",
        stopped,
        "arm_fail",
        arm[-1] if arm else 0,
    )


def new_phase() -> dict:
    o = dict.fromkeys(
        (
            "past",
            "pastmax",
            "n",
            "roff",
            "foff",
            "s",
            "sq",
            "missed",
            "dbl",
            "hi",
            "wins",
        ),
        0,
    )
    o.update(garbled=0, wmax=0, late=0, rmin=10**9, rmax=-(10**9))
    return o


def mode_sum(f: str) -> None:
    t = text(f)
    header(f, t)
    out, drops, full, pll = {}, [], {}, {}
    lastwin, holdn, lost_err = None, 0, 0
    for ln in t.splitlines():
        if "gen_late=" in ln:
            lost_err += (
                lastwin is not None
            )  # the ERR line after the previous WIN line was lost
            lastwin = dict(INT_KV.findall(ln))
            continue
        if m := re.search(
            r"PLL (\w+) phase=(\w+) period=(\d+) lock=(\d+) misses=(\d+) early_n=(\d+)",
            ln,
        ):
            pll.setdefault(m[2], []).append((int(m[3]), int(m[4]), int(m[6])))
            continue
        if m := re.search(r"DROP (.*)", ln):
            drops.append(dict(re.findall(r"(\w+)=(-?\w+)", m[1])))
            continue
        if not (m := ERR.search(ln)):
            continue
        g = m.groups()
        tag, ph, lv = g[0], g[1], float(g[2])
        if tag == "drop":
            lastwin = None
            continue
        if tag == "hold":
            ph = "hold"
            holdn += 1
            if holdn == 1:  # the first hold window starts at the phase change
                lastwin = None
                continue
        w, lastwin = lastwin or {}, None
        if lv == 100:
            f2 = full.setdefault(ph, [0, 0, 0])
            if "halves" in w:
                f2[0] += int(w.get("hi_at_zc", 0))
                f2[1] += int(w["halves"])
            else:
                f2[2] += 1  # the WIN line before this ERR line was lost
            continue
        o = out.setdefault(ph, new_phase())
        n, mean, sd = int(g[3]), float(g[7]), float(g[8])
        o["n"] += n
        o["roff"] += int(g[4])
        o["foff"] += int(g[10])
        if n:
            o["rmin"] = min(o["rmin"], int(g[5]))
            o["rmax"] = max(o["rmax"], int(g[6]))
        o["s"] += mean * n
        o["sq"] += (sd * sd + mean * mean) * n
        o["wmax"] = max(o["wmax"], int(g[16]))
        o["wins"] += 1
        o["past"] += int(g[17])
        o["pastmax"] = max(o["pastmax"], int(g[18]))
        if "missed" in w:
            o["missed"] += int(w["missed"])
            o["dbl"] += int(w["dbl"])
            o["hi"] += int(w["hi_at_zc"])
            o["late"] += int(w.get("gen_late", 0))
        else:
            o["garbled"] += 1  # the WIN line before this ERR line was lost
    for ph, o in out.items():
        n = max(o["n"], 1)
        m = o["s"] / n
        sd = math.sqrt(max(o["sq"] / n - m * m, 0))
        print(
            f"  {ph:9} gates={o['n']} err {o['rmin']}..{o['rmax']} mean {m:.0f} sd {sd:.0f} | >100us start/end "
            f"{o['roff']}/{o['foff']} | missed {o['missed']} dbl {o['dbl']} hi_at_zc {o['hi']} | wmax {o['wmax']} | "
            f"gate off past crossing {o['past']} (max {o['pastmax']} us) | gen_late {o['late']} | wins {o['wins']} "
            f"garbled {o['garbled']}"
        )
    lost_err += lastwin is not None  # a WIN line left pending at the end of the capture
    if lost_err:
        print(f"  WIN lines whose ERR line was lost: {lost_err}")
    if not out and not full:
        empty.append(f)
    for ph, (h, n, bad) in full.items():
        print(f"  100% {ph}: gate high at {h}/{n} crossings, garbled {bad}")
    for d in drops:
        print(
            "  DROP "
            + " ".join(
                f"{k}={d.get(k)}"
                for k in (
                    "n",
                    "gated_drop_halves",
                    "relock",
                    "relock_us",
                    "relock_halves",
                    "rise_off",
                    "rise_min",
                    "rise_max",
                )
            )
        )
    for ph, rows in pll.items():
        print(
            f"  PLL {ph}: period {min(x[0] for x in rows)}..{max(x[0] for x in rows)} lock states "
            f"{sorted({x[1] for x in rows})} early_n {max(x[2] for x in rows)} n={len(rows)}"
        )


BKEYS = (
    "rises",
    "missed",
    "dbl",
    "past",
    "late",
    "min",
    "max",
    "mean",
    "exp",
    "period",
    "lock",
    "misses",
)


def mode_win(f: str) -> None:
    t = text(f)
    header(f, t)
    pll = win = b = None
    rows = lost = blost = 0
    for ln in t.splitlines():
        if "PLL " in ln:
            pll = dict(KV.findall(ln.split("PLL ", 1)[1]))
        elif "BWIN " in ln:
            b = dict(KV.findall(ln.split("BWIN ", 1)[1]))
        elif "WIN " in ln and "gen_late" in ln:
            lost += win is not None  # the ERR line after the previous WIN line was lost
            win = dict(KV.findall(ln.split("WIN ", 1)[1]))
        elif m := re.search(
            r"phase=(\w+).*rise n=(\d+) off=(\d+) min=(-?\d+) max=(-?\d+) mean=(-?[\d.]+) sd=([\d.]+).*"
            r"past=(\d+) pastmax=(\d+)",
            ln,
        ):
            ph, n, off, mn, mx, mean, sd, past, pastmax = m.groups()
            rows += 1
            w, p = win or {}, pll or {}
            print(
                f"  {ph:15} n={n:>5} rise {mn:>5}..{mx:>5} mean {float(mean):7.1f} sd {float(sd):5.1f} off100={off:>4}"
                f" | missed {w.get('missed', '?')} dbl {w.get('dbl', '?')} hi {w.get('hi_at_zc', '?')} halves "
                f"{w.get('halves', '?')} past {past} (max {pastmax}) after_zc {w.get('after_zc', '?')} (max "
                f"{w.get('after_max', '?')}) late_inj {w.get('late_inj', '?')} gen_late {w.get('gen_late', '?')} | "
                f"period {p.get('period', '?')} lock {p.get('lock', '?')} misses {p.get('misses', '?')}"
            )
            if b:
                b = (
                    dict.fromkeys(BKEYS, "?") | b
                )  # a truncated BWIN line shows its missing fields as ?
                print(
                    f"    B: rises {b['rises']} missed {b['missed']} dbl {b['dbl']} past {b['past']} late {b['late']} "
                    f"err {b['min']}..{b['max']} mean {b['mean']} exp {b['exp']} period {b['period']} lock {b['lock']} "
                    f"misses {b['misses']}"
                )
            elif ph.startswith("dual"):
                blost += 1
                print("    B: line lost")
            pll = win = b = None
    if lost := lost + (win is not None):
        print(f"  WIN lines whose ERR line was lost: {lost}")
    if blost:
        print(f"  dual windows whose BWIN line was lost: {blost}")
    if not rows:
        empty.append(f)


def mode_rl(f: str) -> None:
    t = text(f)
    header(f, t)
    tot = dict.fromkeys(
        ("n", "off", "az", "miss", "dbl", "past", "late", "hi", "gen_late", "wins"), 0
    )
    mn, mx, wmax, garbled, dark = 10**9, -(10**9), 0, 0, 0
    keys = (
        ("az", "after_zc"),
        ("miss", "missed"),
        ("dbl", "dbl"),
        ("late", "late_inj"),
        ("hi", "hi_at_zc"),
        ("gen_late", "gen_late"),
    )
    for m in re.finditer(r"WIN rl phase=randlate[^\n]*", t):
        d = dict(INT_KV.findall(m[0]))
        if any(src not in d for _, src in keys):
            garbled += 1  # a truncated line
            continue
        for k, src in keys:
            tot[k] += int(d[src])
        tot["wins"] += 1
    errs = 0
    for m in re.finditer(
        r"ERR rl phase=randlate level=[\d.]+ rise n=(\d+) off=(\d+) min=(-?\d+) max=(-?\d+)[^\n]*"
        r"width min=\d+ max=(\d+) past=(\d+)",
        t,
    ):
        n, off, a, b, w, p = map(int, m.groups())
        errs += 1
        tot["n"] += n
        tot["off"] += off
        tot["past"] += p
        wmax = max(wmax, w)
        if n:
            mn, mx = min(mn, a), max(mx, b)
        else:
            dark += 1  # no gate rise: its min/max are placeholders, not a 0 us error
    ev = [
        tuple(map(int, e))
        for e in re.findall(r"RLEV s=(\d+)[^\n]*after_zc=\+(\d+) missed=\+(\d+)", t)
    ]
    rise = f"{mn} .. {mx}" if mn <= mx else "none measured"
    print(f, tot, "rise", rise, "wmax", wmax, "events(s,az,miss)", ev)
    if dark:
        print(f"  {dark} randlate windows with no gate rise")
    if garbled:
        print(f"  {garbled} truncated WIN randlate lines left out")
    if errs != tot["wins"] + garbled:
        print(
            f"  {tot['wins']} WIN and {errs} ERR randlate lines: some lines were lost"
        )
    if not tot["wins"]:
        empty.append(f)


def mode_early(f: str) -> None:
    txt = text(f)
    header(f, txt)
    ev, cur, garbled = [], None, 0
    fields = ("t", "rmin", "rmax", "rises", "missed", "period", "past", "hi")
    for ln in txt.splitlines():
        if "ACQ " not in ln:
            continue
        d = dict(INT_KV.findall(ln))
        if any(k not in d for k in fields):
            garbled += 1  # a truncated line
            continue
        t = int(d["t"])
        if cur is None or t < cur[-1][0]:
            cur = []
            ev.append(cur)
        cur.append(tuple(int(d[k]) for k in fields))
    if garbled:
        print(f"  {garbled} truncated ACQ lines left out")
    # fast() runs every 100 ms apart from the 1 s tick, so the first sample lands up to ~100 ms in
    if dropped := len([e for e in ev if not (e[0][0] < 150 and len(e) > 20)]):
        print(f"  {dropped} events left out (late first sample or cut short)")
    ev = [e for e in ev if e[0][0] < 150 and len(e) > 20][:10]
    if not ev:
        print(f, "no early pulse events")
        empty.append(f)
        return
    # samples without a gate rise log placeholder extrema: leave them out, and count events with none apart
    lit = [x for e in ev for x in e if x[3]]
    err = (
        f"{min(x[1] for x in lit)} .. {max(x[2] for x in lit)}"
        if lit
        else "none measured"
    )
    dark = sum(not any(x[3] for x in e) for e in ev)

    def settled(e: list[tuple[int, ...]]) -> int | None:
        """Time of the first good sample after the last bad one (no gate counts as bad); None if not observed."""
        bad = [i for i, x in enumerate(e) if not x[3] or x[1] < 0 or x[2] > 60]
        nxt = (bad[-1] + 1) if bad else 0
        return e[nxt][0] if nxt < len(e) else None

    st = [settled(e) for e in ev]
    settle = "not observed" if None in st else max(st)
    miss = sum(x[4] for e in ev for x in e)
    past = sum(x[6] for e in ev for x in e)
    per = [x[5] for e in ev for x in e]
    print(
        f,
        "events",
        len(ev),
        "err",
        err,
        "dark events",
        dark,
        "settled by",
        settle,
        "ms",
        "halves without gate",
        miss,
        "past",
        past,
        "period",
        min(per),
        "..",
        max(per),
    )


def mode_j60(f: str) -> None:
    t = text(f)
    header(f, t)
    rows = re.findall(
        r"ERR j60 phase=(j60l(\d+)e\d) level=[\d.]+ rise n=(\d+) off=(\d+) min=(-?\d+) max=(-?\d+) mean=(-?[\d.]+)",
        t,
    )
    # a window with no gate rise logs zero min/max/mean: count it apart, never as a measured window
    unmeasured = sum(x[2] == "0" for x in rows)
    rows = [x for x in rows if x[2] != "0"]
    if unmeasured:
        print(f, "windows with no gate rise", unmeasured)
    if not rows:
        empty.append(f)
    for lv in ("75", "50"):
        r = [x for x in rows if x[1] == lv]
        if not r:
            print(f, lv, "%", "no measured windows")
            continue
        means = [float(x[6]) for x in r]
        print(
            f,
            lv,
            "%",
            "windows",
            len(r),
            "mean",
            min(means),
            "..",
            max(means),
            "rise",
            min(int(x[4]) for x in r),
            "..",
            max(int(x[5]) for x in r),
            "early windows (mean<-100)",
            sum(m < -100 for m in means),
            "partly early (mean<0)",
            sum(-100 <= m < 0 for m in means),
            "means",
            " ".join(f"{m:.0f}" for m in means),
        )
    if per := [int(x) for x in re.findall(r"PLL j60 phase=\w+ period=(\d+)", t)]:
        print("  PLL period", min(per), "..", max(per))


MODES = {
    "sum": mode_sum,
    "win": mode_win,
    "rl": mode_rl,
    "early": mode_early,
    "j60": mode_j60,
}

if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in MODES:
        sys.exit(__doc__)
    for cap in sys.argv[2:]:
        MODES[sys.argv[1]](cap)
    if empty:
        sys.exit(f"no {sys.argv[1]} data in: {' '.join(empty)}")
