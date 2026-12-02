"""sum.py run-*.txt: one summary line per schtest capture (cases, delays, soak, heap, resets)."""

import pathlib
import re
import sys

ANSI = re.compile(r"\x1b\[[0-9;]*m")
CRASH = re.compile(
    r"rst cause|Guru|abort\(\)|Backtrace|panic|HardFault|FATAL|CHECK failed|Sanitizer|runtime error"
)
CHECKS = [
    ("inline8", r"CASEFIRE inline8 elapsed"),
    ("inline4", r"CASEFIRE inline4 elapsed"),
    ("string", r"CASEFIRE string .*ok=1"),
    ("shared_ptr", r"CASEFIRE shared_ptr elapsed=.*use_count=1"),
    ("sp_freed", r"CASEFIRE shared_ptr_freed_after_recycle expired=1"),
    ("fn_rvalue", r"CASEFIRE std_function_rvalue .*ok=1"),
    ("u64", r"CASEFIRE u64_align8 .*ok=1"),
    ("double", r"CASEFIRE double .*ok=1"),
]
DELAYS = ("interval_delay", "script_string", "script_int", "script_none")


def num(line: str | None, key: str) -> int | None:
    m = re.search(key + r"=(-?\d+)", line or "")
    return int(m[1]) if m else None


def first(lines: list[str], text: str) -> str | None:
    return next((line for line in lines if text in line), None)


def summary(path: str) -> str:
    lines = [
        ANSI.sub("", line)
        for line in pathlib.Path(path)
        .read_text(encoding="utf-8", errors="replace")
        .splitlines()
    ]
    txt = "\n".join(lines)
    ok = {k: bool(re.search(p, txt)) for k, p in CHECKS}
    ok["interval12x6"] = len(re.findall(r"CASEFIRE interval12 n=\d+ .*ok=1", txt)) == 6
    ok["interval16x6"] = len(re.findall(r"CASEFIRE interval16 n=\d+ .*ok=1", txt)) == 6
    ok["mutable123"] = re.findall(r"CASEFIRE mutable_interval k=(\d+)", txt) == [
        "1",
        "2",
        "3",
    ]
    # the lvalue case exists only with SchedulerCallback; the source must stay callable after the copy
    if "std_function_lvalue size" in txt:
        ok["fn_lvalue"] = (
            "CASEFIRE std_function_lvalue elapsed" in txt
            and "source_still_callable=1" in txt
        )
    bad = [k for k, v in ok.items() if not v]
    delays = {k: [] for k in DELAYS}
    for line in lines:
        m = re.search(
            r"DELAYFIRE (\S+) elapsed=(\d+) expected=(\d+)(?: ok=(\d))?", line
        )
        if m and m[1] in delays:
            delays[m[1]].append((int(m[2]) - int(m[3]), m[4]))
    late = [d for v in delays.values() for d, _ in v]
    dbad = sum(o == "0" for v in delays.values() for _, o in v)
    out = f"{path}: cases {sum(ok.values())}/{len(ok)}" + (
        f" FAIL {bad}" if bad else ""
    )
    out += " | delays " + ",".join(f"{k}={len(v)}" for k, v in delays.items())
    out += f" bad={dbad} late {min(late, default=None)}..{max(late, default=None)} ms"
    soak = [line for line in lines if "HEAP soak" in line]
    if end := first(lines, "HEAP soak_end"):
        start = first(lines, "HEAP soak_start")
        rs = re.search(r"rearm set=(\d+) fired=(\d+) cancel=(\d+) bad=(\d+)", end)
        dr = re.search(r"dr iter=(\d+) fired=(\d+) bad=(\d+) spbad=(\d+)", end)
        tk = re.search(r"task sent=(\d+) ran=(\d+) bad=(\d+)", end)
        free = [num(line, "free") for line in soak]
        out += f" | rearm {rs[1]}/{rs[2]}/{rs[3]} bad={rs[4]}"
        out += f" | dontrun {dr[1]} oldfired={dr[2]} ran={dr[3]} spbad={dr[4]}"
        out += f" | task {tk[1]}/{tk[2]} bad={tk[3]} | casebad={num(end, 'casebad')}"
        out += f" | free {num(start, 'free')}->{num(end, 'free')} (soak samples {min(free)}..{max(free)})"
        out += f" live {num(start, 'live')}->{num(end, 'live')}"
    else:
        out += f" | soak lines {len(soak)} (no soak_end)"
    if rxsum := [line for line in lines if "RXSUM" in line]:
        rxfail = sum(bool(re.search(r"RX case=\S+ .*ok=0", line)) for line in lines)
        done = any("RXDONE" in line for line in lines)
        out += f" | {rxsum[-1].split('RXSUM ', 1)[1]} ok0lines={rxfail}"
        out += "" if done else " NO RXDONE"
    if first(lines, "TASKFAIL"):
        out += " | TASKFAIL"
    setups = sum("SCHTEST setup" in line for line in lines)
    crashes = sum(bool(CRASH.search(line)) for line in lines)
    return out + f" | setups={setups} crashlines={crashes}"


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        print(summary(arg))
