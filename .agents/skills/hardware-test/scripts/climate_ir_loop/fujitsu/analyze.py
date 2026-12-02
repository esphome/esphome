"""analyze.py RUN.jsonl [BASE.jsonl]: decode every looped-back frame, check TX frames against fujitsu_ref and RX
entity states against the reference decode; with BASE, compare the ARRAH2E TX frames and A RX states step by step.
-v also prints cross-model RX mismatches."""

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


def hx(b: list[int] | None) -> str:
    return " ".join(f"{x:02X}" for x in b) if b else "-"


def frames_from(lines):
    """(HH:MM:SS or None, bytes) per raw dump, in order, from log lines (API messages or a serial capture)."""
    out, raw = [], None
    for line in lines:
        if "remote.raw" not in line:
            continue
        line = ANSI.sub("", line).strip()
        ts = re.match(r"^\[(\d\d:\d\d:\d\d)", line)
        m = PFX.sub("", re.sub(r"^\[[0-9:.]+\]", "", line))
        if m.startswith("Received Raw:"):
            raw = [ts[1] if ts else None, m[len("Received Raw:") :]]
            out.append(raw)
        elif raw is not None:
            raw.append(m)
    return [
        (
            r[0],
            raw_to_bytes(
                [
                    int(x)
                    for x in "".join(r[1:]).replace(" ", "").strip(",").split(",")
                    if x
                ]
            ),
        )
        for r in out
    ]


def load(path, ser=None):
    """Steps of a drive.py run. Each step sends exactly one frame, so frames are matched to steps in order."""
    steps, info, logs = [], {}, []
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        d = json.loads(line)
        if d["type"] == "info":
            info[d["name"]] = d
        elif d["type"] == "step":
            steps.append({**d, "states": None})
        elif d["type"] == "states":
            steps[d["i"]]["states"] = d["states"]
        elif d["type"] == "log":
            logs.append(d["msg"])
    frames = frames_from(
        pathlib.Path(ser).read_text(encoding="utf-8", errors="replace").splitlines()
        if ser
        else logs
    )
    for s in steps:
        s["rxb"] = []
    if ser:
        # serial capture stamps whole host seconds; steps are 3 s apart, so a frame goes to the last step started
        # at or before its second
        starts = [
            time.strftime("%H:%M:%S", time.localtime(int(s["ts"]))) for s in steps
        ]
        for ts, f in frames:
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
    return {
        "mode": MODE[d["mode"]],
        "t": d["temp"],
        "fan": FAN[d["fan"]],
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
            if not ok:
                print("INJECT MISMATCH", s["tag"], "got", hx(b), "sent", hx(s["bytes"]))
        air = b
        for ent, model in rxmodel.items():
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
            if not ok and (same or "-v" in sys.argv):
                print(
                    "RX MISMATCH",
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
                or s["tag"].startswith(("handset", "arrew4e 72F", "arrah2e field"))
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
        base, _ = load(args[1], ser(args[1]))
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


main()
