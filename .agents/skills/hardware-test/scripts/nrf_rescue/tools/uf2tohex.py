"""uf2tohex.py IN.uf2 OUT.hex [START]: write the app part (START, default 0x26000, up to the last non-FF byte) of a
UF2 as Intel hex."""

import pathlib
import struct
import sys

from intelhex import IntelHex

data = pathlib.Path(sys.argv[1]).read_bytes()
start = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x26000
mem = {}
nblocks = len(data) // 512
for off in range(0, len(data), 512):
    b = data[off : off + 512]
    m0, m1, _flags, addr, size, _no, total = struct.unpack("<7I", b[:28])
    if m0 != 0x0A324655 or m1 != 0x9E5D5157 or total != nblocks:
        sys.exit(f"bad UF2 block at offset {off:#x}; the backup is damaged")
    for i in range(size):
        mem[addr + i] = b[32 + i]
end = max(a for a, v in mem.items() if a >= start and v != 0xFF) + 1
if end > max(mem):
    # CURRENT.UF2 stops at 0xE9000, short of the app area's end: an image that reaches it may be cut off
    sys.exit(
        f"app data runs to the end of the UF2 coverage ({end:#x}); the backup may be truncated"
    )
if gaps := sum(a not in mem for a in range(start, end)):
    sys.exit(
        f"{gaps} bytes of {start:#x}..{end:#x} missing from the UF2; the backup is damaged"
    )
print(
    f"blocks cover {min(mem):#x}..{max(mem) + 1:#x}; app {start:#x}..{end:#x} ({end - start} B)"
)
ih = IntelHex()
for a in range(start, end):
    ih[a] = mem[a]
ih.write_hex_file(sys.argv[2])
