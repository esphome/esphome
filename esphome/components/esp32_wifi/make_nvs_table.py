"""Print the Wi-Fi driver's settings table as C++, read from the driver library that the build links.

CMake runs this with ESP-IDF's Python: make_nvs_table.py OBJDUMP LIBRARY SOFTAP. The driver fills the table with
one call per entry. The arguments are constants, so each is the last value its register got before the call. A mistake
here is harmless: at boot the table is used only when it is the same as the driver's own.
"""

from collections.abc import Callable
from functools import partial
import re
import subprocess
import sys

INIT = "wifi_nvs_cfg_init"
SOURCE = """\
// Made by make_nvs_table.py from the Wi-Fi library of this build
#include "esphome/components/esp32_wifi/nvs_table.h"

extern "C" uint8_t s_wifi_nvs[];

namespace esphome::esp32_wifi {{

extern const WifiSetting NVS_TABLE[] = {{
{entries}
}};
extern const size_t NVS_TABLE_SIZE = {count};

}}  // namespace esphome::esp32_wifi
"""
# An instruction, or the symbol the linker puts in the one before it
LINE = re.compile(
    r"^ *\w+:\t[\da-f ]+\t(?P<op>[\w.]+)\t(?P<args>[^#\n]*)"
    r"|^\t+(?P<place>\w+): (?P<kind>R_\w+)\t(?P<symbol>\w+)(?:\+0x(?P<offset>\w+))?",
    re.MULTILINE,
)
RISCV_ARGS = [f"a{i}" for i in range(1, 8)]
XTENSA_ARGS = ["a11", "a12", "a13", "a14", "a15", "stack0", "stack4"]


def read_calls(code: str, xtensa: bool) -> list[list[int]]:
    """Return the arguments of each call that sets an entry, without its name."""
    literals = {}
    regs = {}
    calls = []
    for m in LINE.finditer(code):
        if symbol := m["symbol"]:
            if m["kind"] == "R_XTENSA_32":
                literals[int(m["place"], 16)] = int(m["offset"] or "0", 16)
            elif symbol == "wifi_nvs_cfg_item_init":
                calls.append([regs[r] for r in (XTENSA_ARGS if xtensa else RISCV_ARGS)])
                regs["a10" if xtensa else "a0"] = 0  # The call worked
            continue
        op = m["op"].removesuffix(".n")
        reg, *args = m["args"].replace(" ", "").split(",")
        if op in ("li", "movi"):
            regs[reg] = int(args[0], 0)
        elif op == "lui":
            regs[reg] = int(args[0], 0) << 12
        elif op == "l32r":
            # objdump prints the place of the constant, then its value
            place, value = re.match(r"\w+, (\w+).*\((\w+)", m["args"]).groups()
            regs[reg] = literals.get(int(place, 16), int(value, 16))
        elif op == "l32i":
            regs[reg] = 0  # Only its table pointer, still null, is passed on
        elif op in ("mv", "mov", "or"):
            regs[reg] = regs.get(args[0])
        elif op == "slli":
            regs[reg] = regs[args[0]] << int(args[1], 0)
        elif op == "addi" and reg != "sp":
            regs[reg] = regs[args[0]] + int(args[1], 0)
        elif op == "s32i" and args[0] == "a1":
            regs[f"stack{args[1]}"] = regs[reg]
    return calls


def make_source(dump: Callable[..., str], softap: bool) -> str:
    """Return the C++ source of the table; dump runs objdump on the library with the given options."""
    code = dump("-dr", "-j", f".text.{INIT}")
    xtensa = "elf32-xtensa" in code
    calls = read_calls(code, xtensa)
    entries = {}
    for number, *rest in calls:
        # Without access point support the default mode is set again
        if number not in entries or not softap:
            entries[number] = rest
    if not entries or any(None in rest for rest in entries.values()):
        raise ValueError("The settings could not be read")
    rows = dump("-s", "-j", f".rodata.{INIT}.str1.{1 if xtensa else 4}")
    text = "".join(re.findall(r"^ \w+ (.{35})", rows, re.MULTILINE))
    names = bytes.fromhex(text).decode("ascii").replace("\0", " ").split()
    # The names are stored in the order of the calls, the table is in the order of the numbers
    lines = [
        f'    {{"{name}", {number}, {", ".join(map(str, numbers))}, s_wifi_nvs + {value}}},'
        for (number, (*numbers, value)), name in sorted(
            zip(entries.items(), names, strict=True)
        )
    ]
    return SOURCE.format(entries="\n".join(lines), count=len(lines))


def run_objdump(tool: str, library: str, *args: str) -> str:
    return subprocess.run(
        [tool, *args, library], check=True, stdout=subprocess.PIPE, text=True
    ).stdout


def main() -> None:
    objdump, library, softap = sys.argv[1:]
    print(make_source(partial(run_objdump, objdump, library), softap == "y"))


if __name__ == "__main__":
    main()
