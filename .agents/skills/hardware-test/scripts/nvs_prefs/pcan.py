"""pcan.py LOG...: summarise the last VALS line of each drive.py log.

Prints whether the restored values are intact (array and 64-bit halves agree), whether g8/g16/g32 agree, the
generation each restored value carries and their spread, the last CHECK line's small/big result (which also covers
the switch, number, select and light), plus boot and error counts.
"""

from pathlib import Path
import re
import sys

VALS = re.compile(
    r"VALS g32=(\d+) g8=(\d+) g16=(\d+) g64=(\d+)/(\d+) dbl=([\d.]+) s9=(\d+)\((\w+)\) a32=(\d+)\((\w+)\) "
    r"a100=(\d+)\((\w+)\) sw=(\d) num=(\d+) sel=opt(\d) lt_on=\d lt_br=([\d.]+)"
)

for path in sys.argv[1:]:
    t = Path(path).read_text(encoding="utf-8", errors="replace")
    name = Path(path).name
    raw = re.findall(r"VALS .*", t)
    m = VALS.search(raw[-1]) if raw else None
    boots = len(re.findall(r"\[nvsdbg:\d+\]: \[boot\] stats", t))
    errs = len(re.findall(r"\[E\]|Open failed|Guru|abort\(|panic", t))
    if not m:
        print(name, "BAD VALS" if raw else "NO VALS", "boots", boots, "errs", errs)
        continue
    v = m.groups()
    g32, g8, g16, hi, lo = (int(x) for x in v[:5])
    dbl = float(v[5])
    s9, a32, a100 = int(v[6]), int(v[8]), int(v[10])
    flags = [v[7], v[9], v[11]]
    globals_ok = g8 == g32 % 256 and g16 == g32 % 65536 and hi == lo
    frac_ok = abs(dbl - int(dbl) - 0.25) < 1e-6 or dbl == 0
    gens = {"g32": g32, "g64": lo, "dbl": int(dbl), "s9": s9, "a32": a32, "a100": a100}
    chk = re.findall(r"CHECK small=(\w+) big=(\w+)", t)
    check = f"check small={chk[-1][0]} big={chk[-1][1]}" if chk else "check MISSING"
    intact = all(x == "ok" for x in flags) and hi == lo and frac_ok
    print(
        name,
        "intact" if intact else "CORRUPT",
        "g8/g16/g32 agree" if globals_ok else "g8/g16/g32 differ",
        check,
        "gens",
        gens,
        "spread",
        max(gens.values()) - min(gens.values()),
        "boots",
        boots,
        "errs",
        errs,
    )
