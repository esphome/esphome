"""ext.py RAW FROM TO [REGEX]: device log lines between the two '### HOST' markers containing FROM and TO, with ANSI
colours stripped, passwords masked and Improv frame and byte lines dropped; REGEX keeps only matching lines."""

import pathlib
import re
import sys

raw = pathlib.Path(sys.argv[1]).open("rb").read().decode("utf-8", "replace")  # noqa: SIM115
raw = re.sub(r"\x1b\[[0-9;]*m", "", raw)
raw = re.sub(r"(Password: |password=).*", r"\1<pw>", raw)  # the password ends the line
raw = re.sub(r"\[V\]\[improv_serial:\d+\]: Byte: 0x..\r?\n", "", raw)
pat = re.compile(sys.argv[4]) if len(sys.argv) > 4 else None
on = False
for line in raw.splitlines():
    host = line.startswith("### HOST")
    if host and sys.argv[2] in line:
        on = True
    if on and "IMPROV" not in line and (pat is None or pat.search(line) or host):
        print(line[:220])
    if host and on and sys.argv[3] in line:
        on = False
