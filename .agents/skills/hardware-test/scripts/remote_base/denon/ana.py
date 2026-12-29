"""ana.py SERIAL [--build p|d] [SEGMENT_PREFIX...]: timing stats only for MARK cases with these prefixes; per MARK case, count decoder lines, triggers and binary sensor edges; check every raw frame.

Raw frames come from `Received Raw:` (dump raw) or `RAWT` (on_raw lambda) lines. Each frame is classified as a
Denon frame (15 bit pairs + stop mark), its 15-bit word (first-sent bit as the top bit) and trailer.
Exits 1 when the board rebooted (boot banner after the first MARK), no MARK was seen, there is not exactly one
`[mark]: DONE` line, a p build has no `denon aAcC` case, or any `denon aAcC` case (transmit_denon, p builds only)
got no Denon decode or `TRIG denon` with its own address A and command C. genrun.sh passes --build from the config
name; without it the build is p when a `denon aAcC` case was seen, else d. Exits 2 when a SEGMENT_PREFIX matches no
MARK case.
"""

import collections
import pathlib
import re
import sys

BM, B0, B1 = 263, 789, 1841
# Only the `ESP_LOGI("mark", "DONE")` line; same pattern as keeloq/ana.py and genrun.sh.
DONE = re.compile(r"\[mark(:[0-9]+)?\]: DONE([^A-Za-z0-9_]|$)")


def classify(t: list[int]) -> str:
    # drop a trailing idle gap (negative last value on on_raw)
    while t and t[-1] < 0:
        t = t[:-1]
    if len(t) != 31:
        return f"len{len(t)}"
    bits = []
    for i in range(15):
        m, s = t[2 * i], -t[2 * i + 1]
        if abs(m - BM) > 80:
            return "badmark"
        if abs(s - B1) < 300:
            bits.append(1)
        elif abs(s - B0) < 200:
            bits.append(0)
        else:
            return "badspace"
    if abs(t[30] - BM) > 80:
        return "badstop"
    word = 0
    for b in bits:  # first-sent bit as the top bit
        word = word << 1 | b
    lsb = sum(b << i for i, b in enumerate(bits))
    a, c, tr = lsb & 31, lsb >> 5 & 255, lsb >> 13
    return f"0x{word:04X} a{a} c{c} tr{tr:02b}"


def main() -> None:
    args = sys.argv[1:]
    build = None
    if "--build" in args:
        i = args.index("--build")
        build = args[i + 1] if i + 1 < len(args) else ""
        del args[i : i + 2]
        if build not in ("p", "d"):
            print(f"usage: --build p|d, got {build!r}")
            sys.exit(2)
    prefixes = tuple(args[1:]) or ("",)
    seg = "boot"
    cnt: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    frames: dict[str, collections.Counter] = collections.defaultdict(
        collections.Counter
    )
    marks: list[int] = []
    gaps: list[int] = []
    pairs: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    spaces: dict[str, list[int]] = collections.defaultdict(list)
    boots = 0
    done = 0
    for line in (
        pathlib.Path(args[0]).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        if seg != "boot" and (
            "rst:" in line
            or "Boot cause" in line
            or "ets Jan" in line
            or "Running through setup" in line
        ):
            boots += 1
        if DONE.search(line):
            done += 1
        if m := re.search(r"MARK (.+?)\s*$", line):
            seg = m.group(1)
            cnt[seg]["presses"] += 1
            continue
        if m := re.search(r"Received ([A-Za-z0-9_ ]+?)(:|$)", line):
            name = m.group(1).strip()
            if name == "Denon":
                d = re.search(r"address=(\d+), command=(\d+)", line)
                name = f"Denon {d.group(1)}/{d.group(2)}"
            cnt[seg][name] += 1
        for key, pat in (
            ("TRIG", r"TRIG denon (\d+) (\d+)"),
            ("BS on", r"BS on"),
            ("BS off", r"BS off"),
        ):
            if m := re.search(pat, line):
                cnt[seg][key + (" " + "/".join(m.groups()) if m.groups() else "")] += 1
        if "GAPT n=" in line:
            t = [
                int(x) for x in re.findall(r"-?\d+", re.sub(r".*GAPT n=\d+ ", "", line))
            ]
            while t and t[-1] < 0:
                t = t[:-1]
            gi = [i for i, v in enumerate(t) if v < -20000]
            if len(gi) == 1:
                g = -t[gi[0]]
                if seg.startswith(prefixes):
                    gaps.append(g)
                pairs[seg][
                    f"{classify(t[: gi[0]])} | gap | {classify(t[gi[0] + 1 :])}"
                ] += 1
            else:
                pairs[seg][f"len{len(t)} gaps{len(gi)}"] += 1
            continue
        raw = None
        if "Received Raw:" in line:
            raw = line.split("Received Raw:")[1]
        elif "RAWT" in line:
            raw = re.sub(r".*RAWT n=\d+ ", "", line)
        if raw is not None:
            t = [int(x) for x in re.findall(r"-?\d+", raw)]
            c = classify(t)
            frames[seg][c] += 1
            if not c.startswith(("len", "bad")) and seg.startswith(prefixes):
                tt = t[:31]
                marks.extend(tt[0::2])
                for s in tt[1::2]:
                    spaces["1" if -s > 1300 else "0"].append(-s)
    for seg, c in cnt.items():
        print(f"== {seg}: " + ", ".join(f"{k}={v}" for k, v in sorted(c.items())))
        if seg in frames:
            print(
                "   frames: "
                + ", ".join(f"{k} x{v}" for k, v in sorted(frames[seg].items()))
            )
        if seg in pairs:
            print(
                "   pairs: "
                + ", ".join(f"[{k}] x{v}" for k, v in sorted(pairs[seg].items()))
            )
    if bad := [p for p in args[1:] if not any(s.startswith(p) for s in cnt)]:
        print(f"ERROR: SEGMENT_PREFIX {', '.join(map(repr, bad))} matches no MARK case")
        sys.exit(2)
    if gaps:
        print(
            f"gap n={len(gaps)} min={min(gaps)} max={max(gaps)} mean={sum(gaps) / len(gaps):.1f}"
        )
    else:
        print("gap n=0")
    if not marks:
        print("marks n=0")
    else:
        print(
            f"marks n={len(marks)} min={min(marks)} max={max(marks)} mean={sum(marks) / len(marks):.1f}"
        )
        for k, v in sorted(spaces.items()):
            print(
                f"space{k} n={len(v)} min={min(v)} max={max(v)} mean={sum(v) / len(v):.1f}"
            )
    print(f"boot lines after the first MARK={boots} done={done}")
    if boots:
        print("FAIL: the board rebooted during the run; counts mix two runs")
    if seg == "boot":
        print("FAIL: no MARK line; empty or wrong capture")
    elif done != 1:
        print(
            f"FAIL: {done} DONE lines (want 1); the capture is truncated or holds two runs"
        )
    # each `denon aAcC` case needs a decode or trigger of its own address and command
    nodec = []
    dcases = 0
    for s, c in cnt.items():
        if m := re.fullmatch(r"denon a(\d+)c(\d+)", s):
            dcases += 1
            ac = f"{m.group(1)}/{m.group(2)}"
            if not c[f"Denon {ac}"] and not c[f"TRIG {ac}"]:
                nodec.append(s)
    how = "from --build"
    if build is None:
        build, how = ("p" if dcases else "d"), "inferred from the denon aAcC cases"
    print(f"build={build} ({how}), {dcases} denon aAcC cases")
    nocase = build == "p" and not dcases
    if nocase:
        print("FAIL: p build but no `denon aAcC` case was seen")
    if nodec:
        print(
            f"FAIL: no Denon decode or trigger with the sent address/command in: {', '.join(nodec)}"
        )
    if boots or seg == "boot" or done != 1 or nodec or nocase:
        sys.exit(1)


if __name__ == "__main__":
    main()
