"""fsum.py LOG: frame summary of a serial log: TX/RX frames, ACK outcomes, Feature Aborts sent, latency."""

from collections import Counter
import pathlib
import re
import sys

EVENTS = (
    (r"Sending: (\S+)", "TX"),
    (r"Received: (\S+)", "RX"),
    (r"Send frame success", "OK"),
    (r"not acknowledged on attempt 1\b", "NACK1"),
    (r"Frame not sent after", "DROP"),
    (r"Send abort.*", "ABRT"),
    (r"latency (\d+) us", "LAT"),
    (r"incorrect on attempt", "BAD"),
    (r"collision|occupied", "COLL"),
)

text = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace")
ev = []
for line in text.splitlines():
    for pat, kind in EVENTS:
        if m := re.search(pat, line):
            ev.append((kind, m.group(1) if m.groups() else m.group(0)))
frames = Counter((k, v) for k, v in ev if k in ("TX", "RX"))
for direction in ("TX", "RX"):
    print(f"{direction} frames:")
    for (k, v), n in sorted(frames.items()):
        if k == direction:
            print(f"  {v:45s} x{n}")
kinds = Counter(k for k, _ in ev)
print(
    "outcomes:", {x: kinds[x] for x in ("OK", "NACK1", "DROP", "BAD", "COLL", "ABRT")}
)
if lat := sorted(int(v) for k, v in ev if k == "LAT"):
    print(
        f"latency n={len(lat)} min={lat[0]} median={lat[len(lat) // 2]} max={lat[-1]} us;"
        f" >20ms: {sum(x > 20000 for x in lat)}"
    )
aborts = Counter(v for k, v in ev if k == "TX" and re.match(r"[0-9A-F]{2}:00:", v))
print("feature aborts we sent:", dict(aborts))
crashes = len(
    re.findall(r"Exception \(|LoadStore|rst cause|Guru|panic|abort\(\)|Backtrace", text)
)
print("crash markers:", crashes, "boots:", text.count("ESPHome version"))
