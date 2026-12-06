"""disload.py ELF...: load instructions inside esphome::crc16 and crc16be of each ESP8266 ELF.

Lists the 16-bit loads: an `l16ui` on a PROGMEM table raises Exception (3) LoadStoreError on the ESP8266.
env: XTENSA_PREFIX, the toolchain prefix (default `xtensa-lx106-elf-`, so the toolchain bin directory on PATH).
"""

import os
from pathlib import Path
import re
import subprocess
import sys

TC = os.environ.get("XTENSA_PREFIX", "xtensa-lx106-elf-")
FUNCS = ("_ZN7esphome5crc16EPKhtttbb", "_ZN7esphome7crc16beEPKhtttbb")
LOAD = re.compile(
    r"^\s*[0-9a-f]+:\s+[0-9a-f]+\s+(l8ui|l16ui|l16si|l32i\.n|l32i|l32r)\s+(.*)$",
    re.MULTILINE,
)

for elf in sys.argv[1:]:
    syms = {}
    nm = subprocess.run(
        [TC + "nm", "-S", elf], capture_output=True, text=True, check=True
    ).stdout
    for line in nm.splitlines():
        p = line.split()
        if len(p) == 4:
            syms[p[3]] = (int(p[0], 16), int(p[1], 16))
    print(Path(elf).name)
    for fn in FUNCS:
        if fn not in syms:
            print(f"  {fn}: not in the ELF")
            continue
        a, n = syms[fn]
        d = subprocess.run(
            [
                TC + "objdump",
                "-d",
                f"--start-address={a:#x}",
                f"--stop-address={a + n:#x}",
                elf,
            ],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        ops = LOAD.findall(d)
        cnt: dict[str, int] = {}
        for o, _ in ops:
            cnt[o] = cnt.get(o, 0) + 1
        short = "crc16be" if "crc16be" in fn else "crc16"
        print(
            f"  {short}: {cnt} 16-bit: {[args for o, args in ops if o.startswith('l16')]}"
        )
