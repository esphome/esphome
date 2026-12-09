"""uartstream.py LOG...: parse the whole UART TX stream as repeats of the reference encoding of each logged frame."""

import hashlib
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from uartenc import enc_hex  # noqa: E402

for path in sys.argv[1:]:
    frames, stream = [], []
    for line in (
        pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        if m := re.search(r"Sending: (\S+)", line):
            frames.append(m.group(1))
        if m := re.search(r">>> (\S+)", line):
            stream += m.group(1).split(":")
    s = ":".join(stream)
    pos = parsed = writes = 0
    # Frames differing only in source encode alike, so count a run of them together;
    # a run is parsed when it has at least one write per frame (extra writes are retries)
    runs = []
    for f in frames:
        e = enc_hex(f)
        if runs and runs[-1][0] == e:
            runs[-1][1] += 1
        else:
            runs.append([e, 1])
    for e, count in runs:
        n = 0
        while s.startswith(e, pos):
            pos += len(e) + 1
            n += 1
        parsed += min(n, count)
        writes += n
    left = len(s[pos:].split(":")) if pos < len(s) else 0
    print(
        pathlib.Path(path).name,
        "frames",
        len(frames),
        "parsed",
        parsed,
        "attempt writes",
        writes,
        "leftover bytes",
        left,
    )
    print("  stream sha", hashlib.sha1(s.encode()).hexdigest()[:12])
