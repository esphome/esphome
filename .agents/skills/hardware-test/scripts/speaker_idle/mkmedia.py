"""Write the speaker idle test media: tone, 50 ms silence, 10 ms full-scale 2 kHz click marker, as 16-bit stereo WAV."""

import math
import struct
import sys
import wave


def make(path, sr, secs, freq, amp):
    n_tone, gap, click = int(sr * secs), sr // 20, sr // 100
    out = bytearray()
    for j in range(n_tone + gap + click):
        if j < n_tone:
            v = amp * math.sin(2 * math.pi * freq * j / sr)
        elif j >= n_tone + gap:
            v = 30000 * math.sin(2 * math.pi * 2000 * j / sr)
        else:
            v = 0
        out += struct.pack("<hh", int(v), int(v))
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(bytes(out))


d = sys.argv[1]
make(f"{d}/a48.wav", 48000, 3.0, 440, 6000)
make(f"{d}/b48.wav", 48000, 3.0, 660, 6000)
make(f"{d}/c44.wav", 44100, 3.0, 550, 6000)
make(f"{d}/ann.wav", 48000, 2.0, 1000, 6000)
make(f"{d}/long48.wav", 48000, 8.0, 440, 6000)
