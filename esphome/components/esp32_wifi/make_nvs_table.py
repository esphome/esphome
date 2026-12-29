"""Write the Wi-Fi driver's settings table as C++, read from the driver library that the build links.

CMake runs this with ESP-IDF's Python: make_nvs_table.py OBJDUMP LIBRARY SOFTAP OUTPUT. The driver fills the table at
boot with wifi_nvs_cfg_init(), one call per entry with constant arguments, so this follows that function's
instructions and notes the calls. Anything unexpected is an error, and the table then stays in RAM.
"""

from pathlib import Path
import re
import subprocess
import sys

MEMBER = "ieee80211_nvs.o"
ENTRY_SIZE = 52
INIT = "wifi_nvs_cfg_init"
ITEM_INIT = "wifi_nvs_cfg_item_init"
DEINIT = "wifi_nvs_deinit"
# The functions that use the table after it is filled
USERS = {
    "wifi_nvs_compare_cfg_diff",
    DEINIT,
    "wifi_nvs_load",
    "wifi_nvs_set",
}
TABLE = (".bss.g_wifi_nvs_cfg", 0)
VALUES = "s_wifi_nvs"

CALLS = ("auipc", "jalr", "call8", "callx8")
LOADS = re.compile(r"l(b|h|w|bu|hu|32i|16ui|16si|8ui|32r)$")
STORES = re.compile(r"s(b|h|w|32i|16i|8i|32ex|32c1i)$")
BRANCHES = {
    "beq",
    "beqz",
    "bge",
    "bgeu",
    "bgeui",
    "blt",
    "bltu",
    "bltui",
    "bne",
    "bnei",
    "bnez",
}
JUMPS = {"j", "jr", "jx", "ret", "retw"}
# Instructions that only change their first register; anything not listed here is refused
MATH = {
    "add",
    "addi",
    "addmi",
    "addx2",
    "addx4",
    "extui",
    "li",
    "lui",
    "mov",
    "moveqz",
    "movi",
    "mul",
    "mv",
    "or",
    "sext",
    "slli",
    "snez",
    "srai",
    "srli",
    "sub",
    "zext.b",
}
OTHER = {".byte", "entry", "memw"}

SOURCE = """\
// Made by make_nvs_table.py from the Wi-Fi library of this build
#include "esphome/components/esp32_wifi/nvs_table.h"

extern "C" uint8_t s_wifi_nvs[];

namespace esphome::esp32_wifi {{

extern const NvsEntry NVS_TABLE[] = {{
{entries}
}};
extern const size_t NVS_TABLE_SIZE = {count};

}}  // namespace esphome::esp32_wifi
"""


class TableError(Exception):
    """The library does not look the way this script knows it."""


def offset(value, distance: int):
    """Add to a number, or to a place given as a section and an offset in it."""
    if isinstance(value, tuple):
        return value[0], value[1] + distance
    return value + distance


class DriverObject:
    """The object file that holds the settings code, as objdump prints it."""

    def __init__(self, dump) -> None:
        """Take a function that returns objdump's output for the given options."""
        symbols = dump("-t", "--special-syms")
        self.symbols = {
            fields[-1]: (fields[-3], int(fields[0], 16))
            for line in symbols.splitlines()
            if len(fields := line.split()) >= 4
            and re.fullmatch("[0-9a-f]{8}", fields[0])
        }
        self.relocs = {}
        for line in dump("-r").splitlines():
            if match := re.match(r"RELOCATION RECORDS FOR \[(\S+)\]", line):
                section = self.relocs.setdefault(match[1], {})
            elif match := re.match(r"([0-9a-f]{8}) (R_\S+)\s+(\S+)", line):
                section.setdefault(int(match[1], 16), {})[match[2]] = match[3]
        self.data = {}
        for line in dump("-s").splitlines():
            if match := re.match(r"Contents of section (\S+):", line):
                content = self.data.setdefault(match[1], bytearray())
            elif match := re.match(r" [0-9a-f]+ (.{35})", line):
                content += bytes.fromhex(match[1])
        self.code = {}
        parts = re.split(
            r"^Disassembly of section (\S+):$", dump("-d"), flags=re.MULTILINE
        )
        for name, text in zip(parts[1::2], parts[2::2]):  # noqa: B905
            self.code[name] = [
                (int(m[1], 16), m[2].removesuffix(".n"), re.split(r"\s*,\s*", m[3]))
                for m in re.finditer(
                    r"^\s*([0-9a-f]+):\t[0-9a-f ]+\t(\S+)\t?([^#<\n]*?)\s*(?:[#<].*)?$",
                    text,
                    re.MULTILINE,
                )
            ]

    def place(self, symbol: str):
        """Return the section and offset of a relocation's symbol."""
        name, _, distance = symbol.partition("+")
        return offset(self.symbols.get(name, (name, 0)), int(distance or "0", 16))

    def word(self, place):
        """Return a constant of the data, or the place it points to."""
        section, start = place
        value = int.from_bytes(self.data[section][start : start + 4], "little")
        reloc = self.relocs.get(section, {}).get(start, {}).get("R_XTENSA_32")
        return value if reloc is None else offset(self.place(reloc), value)

    def text(self, place) -> str:
        section, start = place
        return bytes(self.data[section][start:]).split(b"\0", 1)[0].decode("ascii")


def find_start(code) -> tuple[bool, int]:
    """Return whether this is Xtensa code, and the index of its first instruction, after the constants there."""
    entry = next((i for i, (_, op, _) in enumerate(code) if op == "entry"), None)
    return entry is not None, entry or 0


def address(args, xtensa: bool) -> tuple[str, int]:
    """Return the base register and the distance of a load or store."""
    if xtensa:
        return args[1], int(args[2], 0)
    distance, base = re.fullmatch(r"(-?\w+)\((\w+)\)", args[1]).groups()
    return base, int(distance, 0)


def read_calls(obj: DriverObject, softap: bool):
    """Follow INIT; return the arguments of its ITEM_INIT calls and the number of bytes it allocates."""
    section = f".text.{INIT}"
    code = obj.code[section]
    relocs = obj.relocs[section]
    xtensa, i = find_start(code)
    zero = {"zero": 0, "sp": ("stack", 0)}
    regs = {**zero, "a1": ("stack", 0)} if xtensa else zero
    arg_regs = [f"a{i}" for i in (range(10, 16) if xtensa else range(8))]
    memory = {TABLE: 0}
    calls = []
    size = None
    index = {address: i for i, (address, _, _) in enumerate(code)}
    for _ in range(5000):
        start, op, args = code[i]
        reloc = relocs.get(start, {})
        i += 1
        if op in ("li", "movi"):
            regs[args[0]] = int(args[1], 0)
        elif op == "lui":
            regs[args[0]] = (
                obj.place(reloc["R_RISCV_HI20"]) if reloc else int(args[1], 0) << 12
            )
        elif op in ("mv", "addi") and "R_RISCV_LO12_I" in reloc:
            regs[args[0]] = obj.place(reloc["R_RISCV_LO12_I"])
        elif op in ("mv", "mov") or (op == "or" and args[1] == args[2]):
            regs[args[0]] = regs[args[1]]
        elif op == "addi":
            regs[args[0]] = offset(regs[args[1]], int(args[2], 0))
        elif op == "slli":
            regs[args[0]] = regs[args[1]] << int(args[2], 0)
        elif op == "l32r":
            function = reloc.get("R_XTENSA_ASM_EXPAND")
            regs[args[0]] = (
                obj.word(obj.place(reloc["R_XTENSA_SLOT0_OP"]))
                if function is None
                else ("function", function)
            )
        elif op in ("lw", "sw", "l32i", "s32i"):
            base, distance = address(args, xtensa)
            low = reloc.get("R_RISCV_LO12_I")
            place = obj.place(low) if low else offset(regs[base], distance)
            if op in ("lw", "l32i"):
                regs[args[0]] = memory.get(place, (("loaded", place), 0))
            elif place[0] == "stack" or place == TABLE:
                memory[place] = regs.get(args[0])
            else:
                raise TableError(f"store to {place}")
        elif op in ("beqz", "bnez"):
            value = regs[args[0]]
            if isinstance(value, tuple):
                # The one option it reads is access point support; the other branches test the allocated table
                value = softap if value[0][0] == "loaded" else 1
            if (value == 0) == (op == "beqz"):
                i = index[int(args[1], 16)]
        elif op == "j":
            i = index[int(args[0], 16)]
        elif op in ("ret", "retw"):
            return calls, size
        elif op in CALLS:
            function = reloc.get("R_RISCV_CALL")
            last = False
            if op == "auipc":
                # The jump follows; it is a jr when the call is the last thing the function does
                last = code[i][1] == "jr"
                i += 1
            elif xtensa and regs[args[0]][0] == "function":
                function = regs[args[0]][1]
            result = 0
            if function == ITEM_INIT:
                stack = [memory["stack", 0], memory["stack", 4]] if xtensa else []
                calls.append([regs[r] for r in arg_regs] + stack)
            elif function is None and size is None:
                size = regs[arg_regs[0]]
                result = ("table", 0)
            elif function != "memset":
                raise TableError(f"call of {function}")
            for reg in [r for r in regs if is_scratch(r, xtensa)]:
                del regs[reg]
            regs[arg_regs[0]] = result
            if last:
                return calls, size
        elif op not in OTHER:
            raise TableError(f"unknown instruction {op}")
    raise TableError(f"{INIT} does not end")


def is_scratch(reg: str, xtensa: bool) -> bool:
    """Whether a call may change this register."""
    if xtensa:
        return reg[0] == "a" and int(reg[1:]) >= 8
    return reg[0] in "at"


def successors(code, index, i: int, entries: list[int]) -> list[int]:
    """Return the instructions that can run after instruction i; a jump through a register can reach any block."""
    _, op, args = code[i]
    if op in ("ret", "retw"):
        return []
    if op in ("jr", "jx"):
        return entries
    if op == "j":
        return [index[int(args[0], 16)]]
    result = [i + 1] if i + 1 < len(code) else []
    if op in BRANCHES:
        result.append(index[int(args[-1], 16)])
    return result


def next_state(obj: DriverObject, name: str, instruction, relocs, xtensa: bool, state):
    """Return what the registers hold after an instruction; stop on a possible write to the table.

    state maps a register to "pointer", the address of the driver's pointer, to "table", an address in the table, or
    to the name of a function.
    """
    _, op, args = instruction
    if op in CALLS:
        function = relocs.get("R_RISCV_CALL") or state.get(args[0].split()[0])
        check_call(name, function, xtensa, state)
        if op == "auipc":
            return set_register(state, args[0], function)
        return {r: v for r, v in state.items() if not is_scratch(r, xtensa)}
    low = relocs.get("R_RISCV_LO12_I") or relocs.get("R_RISCV_LO12_S")
    if op == "l32r":
        value = relocs.get("R_XTENSA_ASM_EXPAND")
        if value is None and obj.word(obj.place(relocs["R_XTENSA_SLOT0_OP"])) == TABLE:
            value = "pointer"
        return set_register(state, args[0], value)
    if LOADS.match(op) or STORES.match(op):
        base = state.get(address(args, xtensa)[0])
        at_pointer = base == "pointer" or (low and obj.place(low) == TABLE)
        if LOADS.match(op):
            return set_register(state, args[0], "table" if at_pointer else None)
        if base == "table":
            raise TableError(f"{name} writes to the table")
        if args[0] in state or (at_pointer and name != DEINIT):
            raise TableError(f"{name} stores the table's address")
        return state
    if op in MATH:
        high = relocs.get("R_RISCV_HI20")
        if (high and obj.place(high) == TABLE) or (low and obj.place(low) == TABLE):
            return set_register(state, args[0], "pointer")
        # moveqz can leave its register as it was
        sources = args if op == "moveqz" else args[1:]
        held = [state[r] for r in sources if r in state]
        return set_register(state, args[0], held[0] if held else None)
    if op not in BRANCHES | JUMPS | OTHER:
        raise TableError(f"unknown instruction {op} in {name}")
    return state


def check_call(name: str, function, xtensa: bool, state) -> None:
    """Stop when a call could write to the table that it gets."""
    first = 10 if xtensa else 0
    passed = [i for i in range(8) if state.get(f"a{first + i}") == "table"]
    # Without a name it is one of the preference functions, which get an entry's name as their second argument
    if (
        passed
        and name != DEINIT
        and (passed != [1] or function not in (None, "memcpy"))
    ):
        raise TableError(f"{name} passes the table to {function}")


def set_register(state, reg: str, value):
    result = {r: v for r, v in state.items() if r != reg}
    if value:
        result[reg] = value
    return result


def check_function(obj: DriverObject, name: str) -> None:
    """Stop when a function may write to the table."""
    section = f".text.{name}"
    code = obj.code[section]
    relocs = obj.relocs[section]
    xtensa, start = find_start(code)
    index = {address: i for i, (address, _, _) in enumerate(code)}
    # What follows a jump can only be reached by a jump
    entries = [
        i + 1 for i, (_, op, _) in enumerate(code[:-1]) if i >= start and op in JUMPS
    ]
    seen = {start: {}}
    work = [start]
    while work:
        i = work.pop()
        reloc = relocs.get(code[i][0], {})
        after = next_state(obj, name, code[i], reloc, xtensa, seen[i])
        for following in successors(code, index, i, entries):
            # Paths that meet: a register counts as the table when it is on any of them
            merged = {**after, **seen.get(following, {})}
            if following not in seen or merged != seen[following]:
                seen[following] = merged
                work.append(following)


def check_users(obj: DriverObject) -> None:
    """Stop when the driver uses the table in another way than this component expects."""
    functions = {s.removeprefix(".text.") for s in obj.relocs if s.startswith(".text.")}

    def referring(test) -> set[str]:
        return {
            f
            for f in functions
            if any(
                test(s) for r in obj.relocs[f".text.{f}"].values() for s in r.values()
            )
        }

    users = referring(lambda symbol: obj.place(symbol) == TABLE)
    if users != {*USERS, INIT, ITEM_INIT}:
        raise TableError(f"used by {sorted(users)}")
    # The driver may only free the table through the wrapped function, or when its start has failed
    for function, callers in ((ITEM_INIT, {INIT}), (DEINIT, {"wifi_nvs_init"})):
        if (found := referring(lambda s, f=function: s == f)) != callers:
            raise TableError(f"{function} is called by {sorted(found)}")
    for name in sorted(USERS):
        check_function(obj, name)


def read_table(obj: DriverObject, softap: bool) -> list[str]:
    """Return the table as C++ initializers."""
    calls, size = read_calls(obj, softap)
    # Without access point support the default mode is set twice, and the last one counts
    entries = {call[1]: call for call in calls}
    if sorted(entries) != list(range(len(entries))) or size != ENTRY_SIZE * len(
        entries
    ):
        raise TableError(f"{len(entries)} entries do not fill {size} bytes")
    lines = []
    for number, call in sorted(entries.items()):
        key, _, kind, length, low, high, default, value = call
        name = obj.text(key)
        if not re.fullmatch(r"[\w.\-]{1,31}", name) or value[0] != f".bss.{VALUES}":
            raise TableError(f"entry {number} points outside the known sections")
        if not (
            0 <= kind <= 0xFF
            and 0 <= length <= 0xFFFF
            and -(2**31) <= low < 2**31
            and 0 <= high <= 0xFFFF
            and -(2**31) <= default < 2**31
        ):
            raise TableError(f"entry {number} does not fit")
        lines.append(
            f'    {{"{name}", {number}, {kind}, {length}, {low}, {high}, {default}, {VALUES} + {value[1]}}},'
        )
    return lines


def make_source(dump, softap: bool) -> str:
    """Return the C++ source of the table, from objdump's output."""
    obj = DriverObject(dump)
    check_users(obj)
    lines = read_table(obj, softap)
    return SOURCE.format(entries="\n".join(lines), count=len(lines))


def run_objdump(objdump: str, library: str):
    """Return a function that runs objdump on MEMBER of the library."""

    def dump(*args: str) -> str:
        output = subprocess.run(
            [objdump, *args, library], check=True, capture_output=True, text=True
        ).stdout
        parts = re.split(r"^(\S+):\s+file format .*$", output, flags=re.MULTILINE)
        return dict(zip(parts[1::2], parts[2::2]))[MEMBER]  # noqa: B905

    return dump


def main() -> int:
    objdump, library, softap, path = sys.argv[1:]
    output = Path(path)
    try:
        source = make_source(run_objdump(objdump, library), softap == "y")
    # The build goes on without the table, whatever is wrong
    except Exception as err:  # noqa: BLE001  # pylint: disable=broad-exception-caught
        print(f"{type(err).__name__}: {err}")
        return 1
    # An unchanged file is left alone, or every CMake run would link the firmware again
    if not output.is_file() or output.read_text(encoding="utf-8") != source:
        output.write_text(source, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
