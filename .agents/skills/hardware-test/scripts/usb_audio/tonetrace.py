"""Tone presence per window in an acoustic monitor recording (needs numpy).

usage: tonetrace.py WAV [--freqs 1000,1500] [--win-ms 100] [--thresh 12] [--csv OUT] [--min-gap-ms 300]

Power in the FFT bin of each test frequency against the median of nearby off-tone bins (the local noise floor), in
dB. A window is "tone" when the best test frequency is THRESH dB over its floor, so volume steps do not matter, only
presence. Prints a summary and every gap (run of no-tone windows) with its epoch start (from WAV.start, written by
micrec.sh). Exits non-zero when no window was analysed or no window has the tone.
"""

import argparse
from pathlib import Path
import sys
import wave

import numpy as np


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("wav")
    ap.add_argument("--freqs", default="1000,1500")
    ap.add_argument("--win-ms", type=int, default=100)
    ap.add_argument("--thresh", type=float, default=12.0)
    ap.add_argument("--csv")
    ap.add_argument("--min-gap-ms", type=int, default=300)
    a = ap.parse_args()
    with wave.open(a.wav) as w:
        sr = w.getframerate()
        x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float32)
    start = Path(a.wav + ".start")
    t0 = float(start.read_text(encoding="utf-8")) if start.exists() else 0.0
    win = sr * a.win_ms // 1000
    nw = len(x) // win
    if not nw:
        sys.exit(f"{a.wav}: shorter than one {a.win_ms} ms window, nothing analysed")
    windows = x[: nw * win].reshape(nw, win)
    spec = np.abs(np.fft.rfft(windows * np.hanning(win), axis=1)) ** 2
    snrs = []
    for f in (float(v) for v in a.freqs.split(",")):
        b = round(f / (sr / win))
        tone = spec[:, b - 1 : b + 2].sum(axis=1)
        off = np.concatenate([spec[:, b - 25 : b - 5], spec[:, b + 5 : b + 25]], axis=1)
        floor = np.median(off, axis=1) * 3
        snrs.append(10 * np.log10((tone + 1e-6) / (floor + 1e-6)))
    snr = np.max(np.stack(snrs), axis=0)
    on = snr >= a.thresh
    print(
        f"windows={nw} tone={int(on.sum())} ({100 * on.mean():.1f}%) thresh={a.thresh} dB "
        f"snr median={np.median(snr):.1f} dB"
    )
    k = 0
    while k < nw:
        if on[k]:
            k += 1
            continue
        j = k
        while j < nw and not on[j]:
            j += 1
        if (j - k) * a.win_ms >= a.min_gap_ms:
            end = " (to end)" if j == nw else ""
            print(
                f"GAP start={t0 + k * a.win_ms / 1000:.2f} len={(j - k) * a.win_ms} ms{end}"
            )
        k = j
    if a.csv:
        rms = np.sqrt((windows**2).mean(axis=1))
        rows = (
            f"{t0 + i * a.win_ms / 1000:.3f},{snr[i]:.1f},{rms[i]:.0f}"
            for i in range(nw)
        )
        Path(a.csv).write_text(
            "t,snr_db,rms\n" + "\n".join(rows) + "\n", encoding="utf-8"
        )
    if not on.any():
        sys.exit(f"{a.wav}: no window has the tone")


main()
