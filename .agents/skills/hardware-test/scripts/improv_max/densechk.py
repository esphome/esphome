"""densechk.py RAW...: per capture and boot, SEQ gaps and whether every BURSTSTART is followed by lines 0..39 then BURSTEND.
Exit 1 when any capture has a gap, a damaged burst, or no SEQ lines or bursts at all; a burst cut off by
the end of the capture is skipped."""

import pathlib
import re
import sys

WANT = [
    b"dense burst line %d of 40 padding padding padding\x1b[0m" % k for k in range(40)
] + [b"BURSTEND\x1b[0m"]

rc = 0
for p in sys.argv[1:]:
    segs = pathlib.Path(p).read_bytes().split(b"Running through setup()")
    n_seq = gaps = bursts = good = other_burst = 0
    first = last = "-"
    # each boot (and the log before the first captured boot) is checked on its own;
    # only a boot's first line is the marker's tail
    for idx, seg in enumerate(segs):
        lines = seg.split(b"\n")[1 if idx else 0 : -1]
        seqs = [
            int(m.group(1))
            for ln in lines
            if (m := re.search(rb"\[burst[^\]]*\]: SEQ (\d+)\x1b\[0m\r?$", ln))
        ]
        if seqs:
            first = seqs[0] if first == "-" else first
            last = seqs[-1]
        n_seq += len(seqs)
        gaps += sum(1 for a, b in zip(seqs, seqs[1:], strict=False) if b != a + 1)
        i = 0
        while i < len(lines):
            if b"BURSTSTART" in lines[i]:
                got = [ln.rstrip(b"\r") for ln in lines[i + 1 : i + 42]]
                intact = all(g.endswith(w) for g, w in zip(got, WANT, strict=False))
                if (
                    len(got) < 41 and intact
                ):  # the capture or boot ended inside this burst
                    break
                bursts += 1
                good += len(got) == 41 and intact
                i += 42
                continue
            if b"[burst" in lines[i] and not re.search(
                rb"(SEQ \d+|plain line without arguments)\x1b\[0m\r?$", lines[i]
            ):
                other_burst += 1
            i += 1
    print(
        f"{p}: boots={max(len(segs) - 1, 0)} SEQ {first}..{last} n={n_seq} gaps={gaps} "
        f"dense bursts {good}/{bursts} intact, other broken burst lines {other_burst}"
    )
    if gaps or good != bursts or other_burst or not n_seq or not bursts:
        rc = 1
sys.exit(rc)
