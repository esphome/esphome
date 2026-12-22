"""checkref.py DUMP: check gree_ref.yaa1fb8 against every YAA1FB8 TX line of a host/zz_dump_test.cpp dump (bytes and
exact timings, iFeel report included). Exits 1 on a mismatch."""

import pathlib
import sys

from gree_ref import report, yaa1fb8, yaa1fb8_timings

# climate::ClimateMode and ClimateFanMode values as the dump prints them
MODE_E = {0: "off", 1: "heat_cool", 2: "cool", 3: "heat", 4: "fan_only", 5: "dry"}
FAN_E = {2: "auto", 3: "low", 4: "medium", 5: "high", 6: "middle", 9: "quiet"}
YAA1FB8 = "TX m9 "  # Model::GREE_YAA1FB8

ok = bad = 0
with pathlib.Path(sys.argv[1]).open(encoding="utf-8") as f:
    for line in f:
        if not line.startswith(YAA1FB8):
            continue
        head, sep, raw = line.partition(":")
        if not sep:  # n0: nothing transmitted
            bad += 1
            print("NO TX", head.strip())
            continue
        p = head.split()
        mode = MODE_E[int(p[2][4:])]
        temp = int(p[3][1:])
        fan = FAN_E[int(p[4][1:])]
        swing = int(p[5][1:])
        preset = int(p[6][1:])
        feats = int(p[7][1:], 16)
        ifeel = int(p[8][2:])
        room = float(p[9][1:])
        cmd, sec = yaa1fb8(
            mode, temp, fan, swing in (1, 2), preset == 6, feats, ifeel != 0
        )
        rep = report(room) if ifeel and mode != "off" else None
        exp = [*yaa1fb8_timings(cmd, sec, rep=rep), 0]
        if [int(x) for x in raw.split()] == exp:
            ok += 1
        else:
            bad += 1
            if bad < 5:
                print("MISMATCH", head)
print("match", ok, "mismatch", bad)
sys.exit(1 if bad or not ok else 0)
