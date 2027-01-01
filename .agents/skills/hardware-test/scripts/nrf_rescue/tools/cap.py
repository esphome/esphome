"""cap.py SECONDS OUT [--noopen-until S] [--until-boot]: capture the board's app port (found by NRF_SER), reopening
as needed, and log mode changes (app, boot, absent) with timestamps. --until-boot stops at the first return to the
bootloader after the app ran (its port seen, or no USB for 5 s), or at a bootloader port that comes back and stays 15 s
(an app that reset before USB came up), and exits 1 when SECONDS pass without one."""

import pathlib
import re
import sys
import time

import serial

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from itsyport import find  # noqa: E402

secs = float(sys.argv[1])
until_boot = "--until-boot" in sys.argv
noopen = (
    float(sys.argv[sys.argv.index("--noopen-until") + 1])
    if "--noopen-until" in sys.argv
    else 0.0
)
ansi = re.compile(r"\x1b\[[0-9;]*m")
t0 = time.time()
with pathlib.Path(sys.argv[2]).open("w", encoding="utf-8", buffering=1) as out:

    def log(s: str) -> None:
        out.write(f"[{time.strftime('%H:%M:%S')} +{time.time() - t0:6.1f}] {s}\n")

    def flush_partial() -> None:
        global buf  # noqa: PLW0603
        if buf:
            log(f"[cap] partial: {ansi.sub('', buf.decode(errors='replace'))}")
            buf = b""

    last_mode = None
    absent_t = boot_t = None
    left_boot = reached_boot = False
    s = None
    buf = b""
    while time.time() - t0 < secs:
        dev, mode = find()
        now = time.time()
        if mode != last_mode:
            log(f"[cap] mode {mode} {dev}")
            # the 15 s fallback needs a transition into boot, not a bootloader port already up at start
            boot_t = now if mode == "boot" and last_mode is not None else None
            last_mode = mode
            absent_t = now if mode == "absent" else None
            if mode == "boot" and until_boot and left_boot:
                reached_boot = True
                break
        # a short absence is the bootloader re-enumerating after DFU; only the app or a long absence (an app that
        # never enumerates) means the new image ran
        left_boot |= mode == "app" or (absent_t is not None and now - absent_t >= 5)
        if until_boot and boot_t is not None and now - boot_t >= 15:
            reached_boot = True
            break
        if mode != "app" or time.time() - t0 < noopen:
            if s:
                s.close()
                s = None
                flush_partial()
            time.sleep(0.2)
            continue
        if s is None:
            try:
                s = serial.Serial(dev, 115200, timeout=0.2)
                log("[cap] opened")
            except serial.SerialException as e:
                log(f"[cap] open failed: {e}")
                time.sleep(0.5)
                continue
        try:
            buf += s.read(4096)
        except serial.SerialException as e:
            log(f"[cap] read failed: {e}")
            s = None
            flush_partial()
            time.sleep(0.2)
            continue
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            log(ansi.sub("", line.decode(errors="replace").rstrip("\r")))
    if s:
        s.close()
    flush_partial()
    log("[cap] end")
if until_boot and not reached_boot:
    print(f"cap.py: no return to the bootloader within {secs:.0f} s", file=sys.stderr)
    sys.exit(1)
