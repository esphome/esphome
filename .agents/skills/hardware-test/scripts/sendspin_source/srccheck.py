"""srccheck.py WAV [--pattern]  Checks a recorded source stream.

--pattern: the tonegen.hpp signal (R = counter - 32768 with period 65520, L = 48-sample 1 kHz sine amp 8000
plus hash noise +-512): every frame is checked bit-exactly from R, gaps are counted in frames.
Always: duration, per-channel RMS (dBFS), dominant frequency of channel 0.
"""

import math
import os
import sys
import wave

import numpy as np


def h(x):
    x = x.astype(np.uint64)
    x ^= x >> np.uint64(16)
    x = (x * np.uint64(0x7FEB352D)) & np.uint64(0xFFFFFFFF)
    x ^= x >> np.uint64(15)
    x = (x * np.uint64(0x846CA68B)) & np.uint64(0xFFFFFFFF)
    x ^= x >> np.uint64(16)
    return x


w = wave.open(sys.argv[1])  # noqa: SIM115
ch = w.getnchannels()
sr = w.getframerate()
sw = w.getsampwidth()
if sw not in (2, 4):
    sys.exit(f"FAIL: unsupported sample width {sw} bytes")
raw = w.readframes(w.getnframes())
a = (
    np.frombuffer(raw, dtype="<i2" if sw == 2 else "<i4")
    .reshape(-1, ch)
    .astype(np.int64)
)
n = len(a)
out = [f"frames={n} dur_s={n / sr:.2f} rate={sr} ch={ch} bits={sw * 8}"]
for k in range(ch):
    x = a[:, k].astype(float)
    full = 32768.0 if sw == 2 else 2**31
    rms = math.sqrt(np.mean((x - x.mean()) ** 2)) if n else 0
    out.append(f"ch{k}_rms_dbfs={20 * math.log10(rms / full + 1e-12):.1f}")
if n > sr:
    seg = a[n // 2 - sr // 2 : n // 2 + sr // 2, 0].astype(float)
    sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg))))
    sp[:5] = 0
    out.append(f"ch0_peak_hz={np.argmax(sp) * sr / len(seg):.1f}")
if "--pattern" in sys.argv and (ch != 2 or sw != 2):
    print(" ".join(out), f"pattern=SKIPPED(ch={ch},bits={sw * 8})")
    sys.exit(1)
if "--pattern" in sys.argv:
    sine = np.array(
        [int(round(8000 * math.sin(2 * math.pi * i / 48))) for i in range(48)]
    )
    c = (a[:, 1] + 32768) % 65520
    expL = sine[c % 48] + (h(c) % np.uint64(1025)).astype(np.int64) - 512
    expL = ((expL + 32768) % 65536) - 32768
    badL = int(np.sum(expL != a[:, 0]))
    d = np.diff(c) % 65520
    gaps = np.nonzero(d != 1)[0]
    back = d[gaps] > 32760
    dup = d[gaps] == 0  # the same frame twice in a row
    missing = int(np.sum(d[gaps][~back & ~dup] - 1))
    replayed = int(np.sum(65520 - d[gaps][back] + 1)) + int(np.sum(dup))
    out.append(
        f"pattern_L_mismatch={badL} breaks={len(gaps)} forward_jumps={int(np.sum(~back & ~dup))} missing_frames={missing} backward_jumps={int(np.sum(back))} repeated_frames~={replayed}"
    )
    if np.any(back):
        out.append("note=a_backward_jump_may_be_a_loss_over_0.68s")
    if len(gaps):
        out.append(
            "first_breaks="
            + ",".join(
                f"{g / sr:.3f}s:+{int(d[g]) - 1}"
                for g in gaps[: int(os.environ.get("NB", "8"))]
            )
        )
print(" ".join(out))
if n == 0:
    sys.exit("FAIL: empty recording")
if "--pattern" in sys.argv and (n == 0 or badL or len(gaps)):
    print("PATTERN FAIL: empty recording, L mismatches or counter breaks")
    sys.exit(1)
