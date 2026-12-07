"""analyze.py RUN [BASE_RUN]: per step decoded captures from RUN-ser.txt and RUN.jsonl; YAA1FB8 TX bytes against
gree_ref and the deviation from the component's exact timings, RX inject verdicts, 40 ms and 200 ms gaps, iFeel
reports and their intervals, warnings. With BASE_RUN, step-by-step comparison of bytes and RX states for the steps
both runs share. Exits 1 on a YAA1FB8 TX mismatch, a failed inject, a drive.py run that did not finish or a
comparison difference. Report counts, intervals and warnings are printed for reading, not checked."""

import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from gree_ref import FIXED, decode_raw, hx, items_str, report, yaa1fb8, yaa1fb8_timings

ANSI = re.compile(r"\x1b\[[0-9;]*m")
FEATURE_BIT = {"Turbo": 0, "Light": 1, "Health": 2, "XFan": 3}


def parse_serial(path: str) -> tuple[dict, dict]:
    """Captures per step as (device ms, raw timings), and warning counts per step."""
    steps, warns = {}, {}
    cur, raw, ms = None, None, None
    with pathlib.Path(path).open(encoding="utf-8", errors="replace") as f:
        for line in f:
            text = ANSI.sub("", line).rstrip()
            if m := re.search(r"STEP (\d+)", text):
                cur = int(m[1])
                steps.setdefault(cur, [])
                raw = None
                continue
            if m := re.search(r"capture n=(\d+) at (\d+) ms", text):
                ms = int(m[2])
                continue
            if "No room temperature" in text:
                warns[cur] = warns.get(cur, 0) + 1
            # a climate_ir platform's warning logs as "climate_ir set Warning flag", not under the platform tag
            if "Warning flag" in text and "climate_ir" in text:
                warns[f"{cur}c"] = warns.get(f"{cur}c", 0) + ("cleared" in text)
            if m := re.search(r"\[remote\.raw:\d+\]: ?(.*)$", text):
                body = m[1]
                if body.startswith("Received Raw:"):
                    raw = []
                    steps.setdefault(cur, []).append((ms, raw))
                    body = body[len("Received Raw:") :]
                if raw is not None:
                    raw += [
                        int(x)
                        for x in body.replace(" ", "").strip(",").split(",")
                        if x.strip("-").isdigit()
                    ]
            elif raw is not None and "[remote.raw" not in text:
                raw = None
    return steps, warns


def load(run: str) -> tuple[list, dict, dict, dict, bool]:
    plan, states, done = [], {}, False
    with pathlib.Path(run + ".jsonl").open(encoding="utf-8") as f:
        for line in f:
            d = json.loads(line)
            if d["type"] == "step":
                plan.append(d)
            elif d["type"] == "states":
                states[d["i"]] = d
            elif d["type"] == "done":
                done = True
    caps, warns = parse_serial(run + "-ser.txt")
    return plan, states, caps, warns, done


def summarize(caps: list) -> list:
    return [(ms, decode_raw(r)) for ms, r in caps]


def expected_tx(p: dict, ent_state: dict, feats: dict) -> str | None:
    """Track the Y TX and YI TX state through the steps; returns the entity whose frame this step sends."""
    if p["kind"] == "switch" and p["sw"].startswith("Y "):
        b = FEATURE_BIT[p["sw"][2:]]
        feats["Y"] = (feats["Y"] | (1 << b)) if p["on"] else (feats["Y"] & ~(1 << b))
        return "Y TX"
    if p["kind"] == "climate" and p["ent"] in ("Y TX", "YI TX"):
        old = ent_state.get(p["ent"], {})
        if p["mode"] == "off":
            new = (
                {**old, "mode": "off"}
                if old
                else {"mode": "off", "t": 22, "fan": "auto", "swing": "off"}
            )
        else:
            new = {k: p[k] for k in ("mode", "t", "fan", "swing")}
            new["preset"] = p.get("preset") or old.get("preset")
        ent_state[p["ent"]] = new
        return p["ent"]
    return None


def inject_verdict(p: dict, st: dict, yrx: dict | None) -> str:
    changed = "Y RX" in st.get("changed", [])
    if p["expect"] == "reject":
        return "OK" if not changed else "FAIL(changed)"
    parts = p["expect"].split("/")
    good = (
        yrx
        and yrx["mode"].lower() == parts[0]
        and int(yrx["t"]) == int(parts[1])
        and yrx["fan"].lower() == parts[2]
        and (len(parts) < 4 or yrx["swing"].lower() == parts[3])
    )
    return "OK" if good and changed else "FAIL"


def main() -> int:
    run = sys.argv[1]
    plan, states, caps, warns, done = load(run)
    feats = {"Y": 0x2, "YI": 0x2}
    ent_state = {}
    room = None
    tx_ok = tx_bad = inj_bad = 0
    dev, dev_len, too_short = [], set(), []
    gaps40, gaps200, report_ms = [], [], []
    print(f"== {run}")
    for p in plan:
        i = p["i"]
        dec = summarize(caps.get(i, []))
        line = " | ".join(items_str(it) for _, it in dec) or "-"
        st = states.get(i, {})
        if p["kind"] == "room":
            room = p["t"]
        exp_ent = expected_tx(p, ent_state, feats)
        if exp_ent and exp_ent not in ent_state:
            # a FILTER run without the climate step that sets this entity's state
            print(f"  TX unchecked step {i} {p['tag']}: no earlier {exp_ent} step")
        elif exp_ent:
            s2 = ent_state[exp_ent]
            ife = exp_ent == "YI TX"
            cmd, sec = yaa1fb8(
                s2["mode"],
                s2["t"],
                s2["fan"],
                s2["swing"] == "vertical",
                s2.get("preset") == "sleep",
                feats["YI" if ife else "Y"],
                ife,
            )
            exp = [cmd, sec, FIXED]
            rep = report(room) if ife and s2["mode"] != "off" else None
            got_g = [it[1] for _, items in dec for it in items if it[0] == "gree"]
            # the report appended to the command lands in its capture; the 30 s timer runs free, so a periodic
            # report in its own capture during this step is not part of the frame
            got_r = [
                it[1]
                for _, items in dec
                if any(x[0] == "gree" for x in items)
                for it in items
                if it[0] == "report"
            ]
            ok = got_g == exp and got_r == ([rep] if rep else [])
            et = yaa1fb8_timings(*exp, rep=rep)
            raws = [r for _, r in caps.get(i, [])]
            if raws and len(raws[0]) >= len(et):
                dev.append(
                    max(abs(abs(a) - abs(b)) for a, b in zip(raws[0], et, strict=False))
                )
                dev_len.add(len(et))
            elif raws:
                too_short.append((i, len(raws[0]), len(et)))
            tx_ok += ok
            tx_bad += not ok
            if not ok:
                print(
                    f"  TX MISMATCH step {i} {p['tag']}: exp {[hx(x) for x in exp]} rep {rep} got {line}"
                )
        for _, items in dec:
            for it in items:
                if it[0] == "gap":
                    (gaps40 if it[1] < 100000 else gaps200).append(it[1])
        report_ms += [
            (ms, items[0][1][0], i)
            for ms, items in dec
            if items and items[0][0] == "report"
        ]
        yrx = st.get("states", {}).get("Y RX")
        ys = (
            f"{yrx['mode']}/{yrx['t']:g}/{yrx['fan']}/{yrx['swing']}/{yrx['preset']}"
            if yrx
            else ""
        )
        verdict = inject_verdict(p, st, yrx) if p["kind"] == "inject" else ""
        inj_bad += verdict.startswith("FAIL")
        wtxt = f" warn={warns[i]}" if warns.get(i) else ""
        wtxt += f" cleared={warns[f'{i}c']}" if warns.get(f"{i}c") else ""
        if "warn" in st:
            wtxt += f" flag={st['warn'].get('YI Warning')}"
        print(
            f"{i:3d} {p['kind']:7s} {p.get('tag', ''):40.40s} {line[:150]}  RX[{ys}] {verdict}{wtxt}"
        )
    print(
        f"YAA1FB8 TX vs reference: {tx_ok} match, {tx_bad} mismatch; injects failed: {inj_bad}"
    )
    if dev:
        print(
            f"YAA1FB8 TX raw vs exact component timings: {len(dev)} sequences of {sorted(dev_len)} timings,"
            f" max deviation {max(dev)} us; short captures {too_short}"
        )
    if gaps40:
        print(f"40 ms gaps: n={len(gaps40)} min={min(gaps40)} max={max(gaps40)}")
    if gaps200:
        print(f"200 ms gaps: n={len(gaps200)} min={min(gaps200)} max={max(gaps200)}")
    if report_ms:
        print("standalone reports (device ms, temp, step):", report_ms)
        print(
            "intervals ms:",
            [b[0] - a[0] for a, b in zip(report_ms, report_ms[1:], strict=False)],
        )
    if not done or not plan:
        print("drive.py did not finish its plan")
    cmp_bad = compare(run, sys.argv[2]) if len(sys.argv) > 2 else 0
    return 1 if tx_bad or inj_bad or cmp_bad or not done or not plan else 0


def step_key(p: dict) -> str:
    return json.dumps(
        {k: v for k, v in p.items() if k not in ("ts", "i")}, sort_keys=True
    )


def strip_gaps(xs: list[str]) -> list[str]:
    return [re.sub(r"~[0-9.]+ms", "~gap", x) for x in xs]


def compare(a: str, b: str) -> int:
    pa, sa, ca, _, _ = load(a)
    pb, sb, cb, _, done_b = load(b)
    if not done_b or not pb:
        print(f"compare: {b} did not finish its plan")
        return 1
    ib = {}
    for p in pb:
        ib.setdefault(step_key(p), []).append(p["i"])
    same = diff = rxs = rxd = 0
    seen = {}
    for p in pa:
        k = step_key(p)
        n = seen.get(k, 0)
        seen[k] = n + 1
        if k not in ib or n >= len(ib[k]) or p["kind"] == "wait":
            continue
        j = ib[k][n]
        da = [items_str(it) for _, it in summarize(ca.get(p["i"], []))]
        db = [items_str(it) for _, it in summarize(cb.get(j, []))]
        if strip_gaps(da) == strip_gaps(db):
            same += 1
        else:
            diff += 1
            print(f"  DIFF {p['i']}/{j} {p.get('tag')}: {da} vs {db}")
        sa_st = sa.get(p["i"], {}).get("states", {})
        sb_st = sb.get(j, {}).get("states", {})
        ch = set(sa.get(p["i"], {}).get("changed", [])) | set(
            sb.get(j, {}).get("changed", [])
        )
        # only RX entities both builds have (Y RX exists only in pr.yaml and also decodes legacy frames)
        ch &= sa_st.keys() & sb_st.keys()
        ra = {n: sa_st[n] for n in ch}
        rb = {n: sb_st[n] for n in ch}
        if ra == rb:
            rxs += 1
        else:
            rxd += 1
            print(f"  RXDIFF {p['i']}/{j} {p.get('tag')}: {ra} vs {rb}")
    print(
        f"compare {a} vs {b}: bytes same {same} diff {diff}; RX states same {rxs} diff {rxd}"
    )
    return diff + rxd


sys.exit(main())
