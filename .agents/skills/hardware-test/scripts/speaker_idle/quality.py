"""quality.py CAP...: per capture, source errors, underrun dropouts and media phases with missing or split audio."""

import pathlib
import re
import sys

# tracks per media phase (each track is one tone then one click); the other phases overlap sources
EXPECT = {
    "media_two": 2,
    "rate_change": 2,
    "c44_alone": 1,
    "ann_after_media": 2,
    "gaps": 4,
}
SEG = re.compile(r"SEG start=\S+ end=\S+ dur=([\d.]+) peak=\d+ rms=\d+ f=(\d+)")
bad_any = False
for cap in sys.argv[1:]:
    runs, errs = [], 0
    lines = pathlib.Path(cap).read_text(encoding="utf-8", errors="replace").splitlines()
    for line in lines:
        if "source error" in line:
            errs += 1
        if m := re.search(r"PHASE (\S+)", line):
            runs.append((m.group(1), []))
        elif (m := SEG.search(line)) and runs:
            runs[-1][1].append((float(m.group(1)), int(m.group(2))))
    drops, invalid = {}, []
    for ph, segs in runs:
        if (n := EXPECT.get(ph)) is None:
            continue
        tones = [d for d, f in segs if f < 1500]
        clicks = [d for d, f in segs if d < 15 and f > 1500]
        if short := sum(1 for d in tones if d < 1900):
            drops[ph] = drops.get(ph, 0) + short
        if len(tones) != n or len(clicks) != n or short:
            invalid.append(f"{ph}:tones={len(tones)},clicks={len(clicks)}/{n}")
    bad_any |= bool(errs or invalid)
    print(
        f"{cap.split('/')[-1]}: phases={len(runs)} source_errors={errs} dropouts={drops} invalid={invalid}"
    )
sys.exit(1 if bad_any else 0)
