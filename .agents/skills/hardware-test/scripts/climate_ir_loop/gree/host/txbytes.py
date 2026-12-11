"""txbytes.py DUMP [FILTER]: print the decoded TX of every line of a zz_dump_test.cpp dump (Gree command frames, iFeel
reports and long gaps), for a quick look or a diff between two trees' dumps."""

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from gree_ref import decode_raw, items_str

with pathlib.Path(sys.argv[1]).open(encoding="utf-8") as f:
    for line in f:
        if not line.startswith("TX") or (len(sys.argv) > 2 and sys.argv[2] not in line):
            continue
        head, _, raw = line.partition(":")
        print(
            head.strip(),
            "|",
            items_str(decode_raw([int(x) for x in raw.split() if x != "0"])),
        )
