"""Per stream end: time from sendspin "Stream ended" (or speaker_source IDLE) to "speaker_mixer: Stopped".

usage: endtimes.py DEVLOG [N] (an apilogcap.py capture). Settle and deferred START DBG lines are printed in between.
Fails on a capture gap (apilogcap reconnect markers), an end without Stopped, or fewer than N ends reaching Stopped.
"""

from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).parent))
from devlog import lines, session_gaps  # noqa: E402

start = None
ends = nostop = stopped = 0
for t, text in lines(sys.argv[1]):
    if "Stream ended" in text or (
        "speaker_source_media_player" in text and "IDLE" in text
    ):
        ends += 1
        # a second end line seconds later means the first never reached Stopped
        if start is not None and (t - start).total_seconds() > 5:
            print(f"{start:%H:%M:%S.%f} end -> NO STOP before the next stream end")
            nostop += 1
            start = None
        if start is None:
            start = t
    elif start is not None and "speaker_mixer" in text and "Stopped" in text:
        print(
            f"{start:%H:%M:%S.%f} end -> mixer Stopped in {(t - start).total_seconds() * 1000:.0f} ms"
        )
        start = None
        stopped += 1
    elif "DBG settle" in text or "deferred START" in text:
        print("   ", text[:150])
if start is not None:
    print(f"{start:%H:%M:%S.%f} end -> NO STOP by the end of the capture")
    nostop += 1
# an empty or wrong capture must not read as "no NO STOP lines"
print(f"{ends} stream end lines")
if not ends:
    sys.exit("no stream end in the capture")
if nostop:
    sys.exit(f"{nostop} stream ends without speaker_mixer Stopped")
if len(sys.argv) > 2 and stopped < (want := int(sys.argv[2])):
    sys.exit(f"only {stopped} of {want} stream ends reached speaker_mixer Stopped")
if gaps := session_gaps(sys.argv[1]):
    sys.exit(
        f"{gaps} APILOGCAP SESSION LOST/CONNECT FAILED markers: stream ends may be missing"
    )
