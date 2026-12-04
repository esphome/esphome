"""total.py CAP: frames written by the beep writer (both writes) plus the media frames expected, against the last
played count the USB speaker reported (the PHASE end marker carries the final count). diff=0 means every frame was
reported as played; audio dropped by a suspend is reported too, so it does not prove the frames were heard."""

import pathlib
import re
import sys

# frames per phase for the speaker_idle/mkmedia.py set at 48 kHz; None = not counted (resampled or cut short)
MEDIA = {
    "media_one": 146880,
    "media_two": 293760,
    "gaps": 587520,
    "rate_change": None,
    "mp_stop": None,
    "ann_after_media": None,
    "mixer_concurrent": None,
    "router": None,
}
written = media = last = pend = 0
unknown = set()
with pathlib.Path(sys.argv[1]).open(encoding="utf-8", errors="replace") as f:
    for line in f:
        if m := re.search(r"PHASE (\S+) t=", line):
            written += pend
            pend = 0
            if m[1] in MEDIA:
                if MEDIA[m[1]] is None:
                    unknown.add(m[1])
                else:
                    media += MEDIA[m[1]]
        if m := re.search(r"BEEP2? written frames=(\d+)", line):
            pend = int(m[1])  # cumulative within the beep task
        if m := re.search(r"played=(\d+)", line):
            last = int(m[1])
written += pend
print(
    f"written={written} media_expected={media} sum={written + media} played_last={last} "
    f"diff={last - written - media} unknown_phases={sorted(unknown)}"
)
