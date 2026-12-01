"""quality.py CAP...: phases per capture, source errors and underrun dropouts (tone segments split mid-track)."""

import pathlib
import re
import sys

for cap in sys.argv[1:]:
    ph = None
    drops = {}
    phases = 0
    errs = 0
    lines = pathlib.Path(cap).read_text(encoding="utf-8", errors="replace").splitlines()
    for line in lines:
        if "source error" in line:
            errs += 1
        m = re.search(r"PHASE (\S+)", line)
        if m:
            ph = m.group(1)
            phases += 1
            continue
        m = re.search(
            r"SEG start=\S+ end=\S+ dur=([\d.]+) peak=\d+ rms=\d+ f=(\d+)", line
        )
        if (
            m
            and ph
            and not ph.startswith(("beep", "router", "stop", "mixer_conc", "ann_in"))
        ):
            d = float(m.group(1))
            if 15 < d < 1900 and int(m.group(2)) < 1500:
                drops[ph] = drops.get(ph, 0) + 1
    print(
        f"{cap.split('/')[-1]}: phases={phases} source_errors={errs} dropouts={drops}"
    )
