"""uf2tohex.py IN.uf2 OUT.hex [START]: write the app part (START, default 0x26000, up to the last non-FF byte) of a
UF2 as Intel hex."""

import pathlib
import struct
import sys

from intelhex import IntelHex

data = pathlib.Path(sys.argv[1]).read_bytes()
start = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x26000
mem = {}
for off in range(0, len(data), 512):
    b = data[off : off + 512]
    m0, m1, _flags, addr, size = struct.unpack("<IIIII", b[:20])
    if m0 != 0x0A324655 or m1 != 0x9E5D5157:
        continue
    for i in range(size):
        mem[addr + i] = b[32 + i]
end = max(a for a, v in mem.items() if a >= start and v != 0xFF) + 1
if end > max(mem):
    # CURRENT.UF2 stops at 0xE9000, short of the app area's end: an image that reaches it may be cut off
    sys.exit(
        f"app data runs to the end of the UF2 coverage ({end:#x}); the backup may be truncated"
    )
print(
    f"blocks cover {min(mem):#x}..{max(mem) + 1:#x}; app {start:#x}..{end:#x} ({end - start} B)"
)
ih = IntelHex()
for a in range(start, end):
    ih[a] = mem.get(a, 0xFF)
ih.write_hex_file(sys.argv[2])
