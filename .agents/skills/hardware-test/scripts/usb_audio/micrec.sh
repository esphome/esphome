#!/bin/bash
# micrec.sh DEVICE_NAME SECONDS OUT.wav: bounded 48 kHz 16-bit mono recording from a macOS input (avfoundation), found
# by name so index changes do not matter. Writes OUT.wav.start with the epoch time of the first sample.
NAME=$1; SECS=$2; OUT=$3
IDX=$(ffmpeg -hide_banner -f avfoundation -list_devices true -i "" 2>&1 | sed -n '/audio devices/,$p' | grep -F "] $NAME" | head -1 | sed -E 's/.*\] \[([0-9]+)\].*/\1/')
[ -z "$IDX" ] && { echo "no input named $NAME"; exit 1; }
# stock macOS has no timeout
perl -e 'alarm shift; exec @ARGV' $((SECS + 15)) ffmpeg -hide_banner -loglevel error -y -f avfoundation -i ":$IDX" -t "$SECS" -af aresample=async=1 -ac 1 -ar 48000 -c:a pcm_s16le "$OUT"
# 0 on a full-length recording (-t stops it before the alarm); 142 when the alarm killed it
RC=$?; [ "$RC" -eq 0 ] || { echo "ffmpeg exited $RC, no $OUT.start written" >&2; exit "$RC"; }
# The input takes a second or two to open, so date the first sample from the end of the capture. aresample async fills
# the gaps avfoundation leaves (about 10 % on some USB microphones) with silence; judge gaps of 2 s or more only.
python3 -c 'import sys,time,wave;w=wave.open(sys.argv[1]);print(f"{time.time()-w.getnframes()/w.getframerate():.3f}")' "$OUT" > "$OUT.start"
