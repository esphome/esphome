#!/bin/bash
# mkwav.sh: writes the three on-device WAVs (16 kHz mono 16-bit) with the macOS `say` voice; any TTS that writes
# 16 kHz mono PCM WAVs works the same.
cd "$(dirname "$0")" || exit 1
V=${VOICE:-Samantha}
say -v "$V" -o nabu.wav --data-format=LEI16@16000 "Okay Nabu" &&
  say -v "$V" -o jarvis.wav --data-format=LEI16@16000 "Hey Jarvis" &&
  say -v "$V" -o other.wav --data-format=LEI16@16000 "Good morning"
