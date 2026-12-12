"""analyze.py RUN.jsonl [BASE.jsonl]: decode every looped-back frame, check TX frames against fujitsu_ref and RX
entity states against the reference decode; with BASE, compare the ARRAH2E TX frames and A RX states step by step.
-v also prints cross-model RX mismatches. Exits 1 on a TX, inject or same-model RX mismatch, when a step of either
run timed out waiting for A RX or an advertised receiver reported no state, or when drive.py did not finish its plan
or ran no steps. Cross-model RX, the base differences and the known gaps in KNOWN_GAP (fujitsu_general ignores the
Fahrenheit flag, so the 86 F inject decodes to 29.0; any other state still fails) are informational."""

import json
import pathlib
import re
import sys
import time

from fujitsu_ref import decode, encode_state, encode_util, quantize, raw_to_bytes

ANSI = re.compile(r"\x1b\[[0-9;]*m")
PFX = re.compile(r"^\[[A-Z]\]\[remote\.raw:\d+\]: ?")
MODE = {0: "HEAT_COOL", 1: "COOL", 2: "DRY", 3: "FAN_ONLY", 4: "HEAT"}
FAN = {0: "AUTO", 1: "HIGH", 2: "MEDIUM", 3: "LOW", 4: "QUIET"}
SWING = {0: "OFF", 1: "VERTICAL", 2: "HORIZONTAL", 3: "BOTH"}
# inject tag prefix -> the temperature a known unsupported feature decodes to; only that exact state is exempt
KNOWN_GAP = {"arrew4e 86F": 29.0}


def hx(b: list[int] | None) -> str:
    return " ".join(f"{x:02X}" for x in b) if b else "-"


def ints(text: str) -> list[int]:
    return [int(x) for x in text.replace(" ", "").strip(",").split(",") if x]


def frames_from(lines):
    """(HH:MM:SS or None, bytes) per raw dump, in order, from log lines (API messages or a serial capture)."""
    out, raw = [], None
    for line in lines:
        if "remote.raw" not in line or "[partial]" in line:
            continue
        line = ANSI.sub("", line).strip()
        ts = re.match(r"^\[(\d\d:\d\d:\d\d)", line)
        m = PFX.sub("", re.sub(r"^\[[0-9:.]+\]", "", line))
        if m.startswith("Received Raw:"):
            raw = [ts[1] if ts else None, m[len("Received Raw:") :]]
            out.append(raw)
        elif raw is not None:
            raw.append(m)
    return [(r[0], raw_to_bytes(ints("".join(r[1:])))) for r in out]


def unwrap(stamps) -> list[int]:
    """HH:MM:SS in order to seconds, adding a day at each wrap past midnight."""
    out, day = [], 0
    for st in stamps:
        h, m, sec = map(int, st.split(":")) if st else (0, 0, 0)
        v = h * 3600 + m * 60 + sec + day
        if out and v < out[-1] - 43200:
            day += 86400
            v += 86400
        out.append(v)
    return out


def load(path, ser=None):
    """Steps of a drive.py run with their frames: by host second with a serial capture, else in order (one per step)."""
    steps, info, logs, done = [], {}, [], None
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        d = json.loads(line)
        if d["type"] == "info":
            info[d["name"]] = d
        elif d["type"] == "step":
            steps.append({**d, "states": None})
        elif d["type"] == "rxwait":
            steps[d["i"]]["timeout"] = d["timeout"]
        elif d["type"] == "states":
            steps[d["i"]]["states"] = d["states"]
        elif d["type"] == "log":
            logs.append(d["msg"])
        elif d["type"] == "done":
            done = d["n"]
    if not steps or done != len(steps):
        print(
            f"INCOMPLETE {path}: {len(steps)} steps recorded, plan {done} (drive.py interrupted?)"
        )
        sys.exit(1)
    frames = frames_from(
        pathlib.Path(ser).read_text(encoding="utf-8", errors="replace").splitlines()
        if ser
        else logs
    )
    for s in steps:
        s["rxb"] = []
    if ser:
        # serial capture stamps whole host seconds; steps are over STEP_S (1.2 s) apart and the frame comes early in
        # its step, so a frame goes to the last step started at or before its second
        starts = unwrap(
            time.strftime("%H:%M:%S", time.localtime(int(s["ts"]))) for s in steps
        )
        stamps = unwrap(ts for ts, _ in frames)
        # the first frame may already be past midnight
        if stamps and stamps[0] < starts[0] - 43200:
            stamps = [v + 86400 for v in stamps]
        for ts, (_, f) in zip(stamps, frames, strict=True):
            idx = max((i for i, st in enumerate(starts) if st <= ts), default=None)
            if idx is not None:
                steps[idx]["rxb"].append(f)
    else:
        for s, (_, f) in zip(steps, frames, strict=False):
            s["rxb"].append(f)
    if len(frames) != len(steps):
        print(f"WARNING {path}: {len(frames)} frames for {len(steps)} steps")
    return steps, info


def expect_rx(b, model):
    if len(b) == 7:
        return {"mode": "OFF"} if b[5] == 2 else None
    if len(b) != 16:
        return None
    # the receiver decodes by the frame's own protocol byte, not the entity's model
    d = decode(b, "arrew4e" if b[7] == 0x31 else "arrah2e")
    if not d["valid"]:
        return None  # a bad checksum is dropped by the receiver
    t = d["temp"]
    if d["fahrenheit"] and b[7] == 0x31:
        t = round((t - 32) * 5 / 9 * 2) / 2  # the entity is Celsius in 0.5 steps
    return {
        "mode": MODE.get(d["mode"], "?"),
        "t": t,
        "fan": FAN.get(d["fan"], "?"),
        "swing": SWING[d["swing"]],
    }


def rx_ok(st, exp):
    if exp is None or st is None:
        return st is None
    return all(st[k] == v for k, v in exp.items())


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("-")]

    def ser(run: str) -> str | None:
        p = run.replace(".jsonl", "-ser.txt")
        return p if pathlib.Path(p).exists() else None

    steps, info = load(args[0], ser(args[0]))
    print("advertised step:", {n: i["step"] for n, i in info.items()})
    on = {}
    tally = {}
    invalid = fail = 0
    rxmodel = {"A RX": "arrah2e", "E RX": "arrew4e"}
    for s in steps:
        b = s["rxb"][0] if s["rxb"] else None
        if s["kind"] == "climate":
            ent, model = s["ent"], s["model"]
            if s["mode"] == "off":
                exp, strict = encode_util(2), encode_util(2)
                on[ent] = False
            else:
                q = quantize(model, s["t"])
                exp = encode_state(
                    model,
                    q,
                    s["mode"],
                    s["fan"],
                    s["swing"],
                    not on.get(ent, False),
                    unknown_bit=True,
                )
                strict = encode_state(
                    model, q, s["mode"], s["fan"], s["swing"], not on.get(ent, False)
                )
                on[ent] = True
            ok = b == exp
            key = (ent, s["tag"])
            t = tally.setdefault(key, [0, 0, 0])
            t[0] += 1
            t[1] += ok
            t[2] += b == strict
            s["exp"] = exp
            if not ok or len(s["rxb"]) != 1:
                fail += 1
                print(
                    "TX MISMATCH",
                    ent,
                    s.get("mode"),
                    s.get("t"),
                    s.get("fan"),
                    s.get("swing"),
                    "got",
                    hx(b),
                    "exp",
                    hx(exp),
                    "nframes",
                    len(s["rxb"]),
                )
        else:
            ok = b == s["bytes"]
            t = tally.setdefault(("inject", "frame on the air == injected"), [0, 0, 0])
            t[0] += 1
            t[1] += ok
            if not ok or len(s["rxb"]) != 1:
                fail += 1
                print(
                    "INJECT MISMATCH",
                    s["tag"],
                    "got",
                    hx(b),
                    "sent",
                    hx(s["bytes"]),
                    "nframes",
                    len(s["rxb"]),
                )
        air = b
        if s.get("timeout"):
            invalid += 1
            print("RX TIMEOUT", s["tag"], "(states are from an earlier step)")
            continue
        for ent, model in rxmodel.items():
            if ent in info and (not s["states"] or ent not in s["states"]):
                invalid += 1
                print("RX NO STATE", ent, s["tag"])
                continue
            if not s["states"] or ent not in s["states"] or air is None:
                continue
            exp = expect_rx(air, model)
            ok = rx_ok(s["states"][ent], exp)
            same = (
                (air[7] == (0x31 if model == "arrew4e" else 0x30))
                if len(air) == 16
                else len(air) == 7
            )
            key = (ent, "same-model" if same else "cross-model", s["kind"])
            t = tally.setdefault(key, [0, 0, 0])
            t[0] += 1
            t[1] += ok
            gap_t = next(
                (v for k, v in KNOWN_GAP.items() if s["tag"].startswith(k)), None
            )
            gap = (
                gap_t is not None
                and exp is not None
                and rx_ok(s["states"][ent], {**exp, "t": gap_t})
            )
            fail += not ok and same and not gap
            if not ok and (same or "-v" in sys.argv):
                print(
                    "RX MISMATCH (known gap)" if gap else "RX MISMATCH",
                    ent,
                    s["tag"],
                    hx(air),
                    "state",
                    s["states"][ent],
                    "exp",
                    exp,
                )
            if s["kind"] == "inject" and (
                not same
                or s["tag"].startswith(("handset", "arrew4e 86F", "arrah2e field"))
            ):
                print(f"  RX {ent} <- {s['tag']:28s} {hx(air)} -> {s['states'][ent]}")
    for k, (n, ok, strict) in sorted(tally.items()):
        print(
            k,
            f"{ok}/{n} match",
            f"(strict IRremote, byte 14 per model: {strict}/{n})"
            if k[1] not in ("same-model", "cross-model")
            else "",
        )
    if len(args) > 1:
        base, base_info = load(args[1], ser(args[1]))
        a = [s for s in steps if s["kind"] == "inject" or s["ent"] == "A TX"]
        assert len(a) == len(base), (len(a), len(base))
        same_tx = same_rx = ntx = nrx = 0
        for x, y in zip(a, base, strict=True):
            assert x["tag"] == y["tag"] and x["kind"] == y["kind"]
            if x["kind"] == "climate":
                ntx += 1
                same_tx += x["rxb"] == y["rxb"]
                if x["rxb"] != y["rxb"]:
                    print(
                        "TX vs base DIFF",
                        x["tag"],
                        x.get("t"),
                        [hx(f) for f in x["rxb"]],
                        [hx(f) for f in y["rxb"]],
                    )
            # a timed-out step holds an earlier step's state; this run's are already counted as invalid
            if y.get("timeout") or (
                "A RX" in base_info and "A RX" not in (y["states"] or {})
            ):
                invalid += 1
                print("BASE RX TIMEOUT or NO STATE", y["tag"])
                continue
            if x.get("timeout"):
                continue
            nrx += 1
            sx, sy = (x["states"] or {}).get("A RX"), (y["states"] or {}).get("A RX")
            same_rx += sx == sy
            if sx != sy:
                print(
                    "A RX vs base DIFF",
                    x["tag"],
                    hx(x["rxb"][0] if x["rxb"] else None),
                    sx,
                    "| base",
                    sy,
                )
        print(
            f"vs base: A TX frames identical {same_tx}/{ntx}, A RX states identical {same_rx}/{nrx}"
        )
    if invalid:
        print(f"INVALID RUN: {invalid} steps without a fresh receiver state")
    if fail:
        print(f"FAIL: {fail} TX, inject or same-model RX mismatches")
    if invalid or fail:
        sys.exit(1)


main()
