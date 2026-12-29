"""Tests for the script that reads the Wi-Fi driver's settings table from its library.

The driver code here is a short stand-in, printed the way objdump prints it. The builds in tests/components/wifi read
the real libraries, and they fail when the table cannot be made.
"""

import os
from pathlib import Path
import re
from subprocess import CompletedProcess
from unittest.mock import patch

import pytest

from esphome.components.esp32_wifi import make_nvs_table as nvs

Code = list[tuple[str, ...]]

SYMBOLS = {
    ".LANCHOR2": (nvs.TABLE[0], 0),
    ".LC1": (".rodata.str1.1", 0),
    ".LC2": (".rodata.str1.1", 7),
    "s_wifi_nvs": (".bss.s_wifi_nvs", 0),
}
STRINGS = b"opmode\0sta.ssid\0"
SECTION_DATA = {".rodata.str1.1": STRINGS}
SOFTAP_OFFSET = 36


def riscv_address(reg: str, symbol: str) -> Code:
    return [
        ("lui", f"{reg},0x0", "R_RISCV_HI20", symbol),
        ("mv", f"{reg},{reg}", "R_RISCV_LO12_I", symbol),
    ]


def riscv_call(function: str) -> Code:
    return [("auipc", "ra,0x0", "R_RISCV_CALL", function), ("jalr", "ra # 0 <x>")]


def riscv_item(key: str, *numbers: int, value: str = "s_wifi_nvs") -> Code:
    """One entry: name, number, type, length, lowest, highest, default, place of the value."""
    return [
        *riscv_address("a7", value),
        *(("li", f"a{i},{n}") for i, n in enumerate(numbers, 1)),
        *riscv_address("a0", key),
        *riscv_call(nvs.ITEM_INIT),
    ]


RISCV_TABLE: Code = [
    ("lui", "a5,0x0", "R_RISCV_HI20", ".LANCHOR2"),
    ("lw", "s0,0(a5) # 0 <x>", "R_RISCV_LO12_I", ".LANCHOR2"),
    ("add", "s0,s0,a0"),
]
RISCV_INIT_START: Code = [
    ("addi", "sp,sp,-16"),
    ("sw", "ra,12(sp)"),
    ("li", "a0,104"),
    ("lui", "a5,0x0", "R_RISCV_HI20", "g_osi_funcs_p"),
    ("lw", "a5,0(a5)", "R_RISCV_LO12_I", "g_osi_funcs_p"),
    ("lw", "a5,368(a5)"),
    ("jalr", "a5"),
    *riscv_address("a4", ".LANCHOR2"),
    ("sw", "a0,0(a4)"),
    ("beqz", "a0,@end"),
]
RISCV_SSID = riscv_item(".LC2", 1, 7, 36, 0, 0, 0, value="s_wifi_nvs+0x4")
RISCV_INIT: Code = [
    *RISCV_INIT_START,
    *riscv_item(".LC1", 0, 0, 1, 0, 4, 1),
    *riscv_address("a5", "g_wifi_menuconfig"),
    ("lw", f"a5,{SOFTAP_OFFSET}(a5)"),
    ("beqz", "a5,@ssid"),
    *riscv_item(".LC1", 0, 0, 1, 0, 4, 2),
    ("li", "a5,0", "@ssid"),
    *RISCV_SSID,
    ("lw", "ra,12(sp)", "@end"),
    ("ret", ""),
]
RISCV: dict[str, Code] = {
    nvs.INIT: RISCV_INIT,
    nvs.ITEM_INIT: [*RISCV_TABLE, ("sb", "a1,32(s0)"), ("ret", "")],
    "wifi_nvs_init": [*riscv_call(nvs.INIT), *riscv_call(nvs.DEINIT), ("ret", "")],
    nvs.DEINIT: [*RISCV_TABLE, ("mv", "a0,s0"), ("jalr", "a5"), ("ret", "")],
    # Writes to the setting itself, and gives the name to a function that reads it
    "wifi_nvs_set": [
        *RISCV_TABLE,
        ("lw", "a5,48(s0)"),
        ("sb", "a1,0(a5)"),
        ("mv", "a1,s0"),
        ("jalr", "a5"),
        ("mv", "a1,s0"),
        *riscv_call("memcpy"),
        ("ret", ""),
    ],
    "wifi_nvs_load": [*RISCV_TABLE, ("lbu", "a5,32(s0)"), ("ret", "")],
    "wifi_nvs_compare_cfg_diff": [*RISCV_TABLE, ("ret", "")],
}

# The constants next to the code: a symbol, and what the linker adds to it
XTENSA_LITERALS = {
    "cfg": nvs.TABLE[0],
    "osi": "g_osi_funcs_p",
    "menu": "g_wifi_menuconfig",
    "opmode": ".LC1",
    "ssid": ".LC2",
    "value": "s_wifi_nvs",
    "value4": "s_wifi_nvs",
}
XTENSA_ADDENDS = {"value4": 4}


def l32r(reg: str, literal: str) -> tuple[str, ...]:
    return ("l32r", f"{reg}, 0 <x>", "R_XTENSA_SLOT0_OP", f"literal:{literal}")


def xtensa_call(function: str) -> Code:
    return [
        ("l32r", "a8, 0 <x>", "R_XTENSA_ASM_EXPAND", function),
        ("callx8", "a8"),
    ]


def xtensa_item(key: str, *numbers: int, value: str = "value") -> Code:
    """One entry; the call passes the last two arguments on the stack."""
    *in_regs, default = numbers
    return [
        ("movi.n", f"a8, {default}"),
        ("s32i.n", "a8, a1, 0"),
        l32r("a8", value),
        ("s32i.n", "a8, a1, 4"),
        *(("movi.n", f"a{i}, {n}") for i, n in enumerate(in_regs, 11)),
        l32r("a10", key),
        *xtensa_call(nvs.ITEM_INIT),
    ]


XTENSA_TABLE: Code = [
    ("entry", "a1, 48"),
    l32r("a2", "cfg"),
    ("l32i.n", "a2, a2, 0"),
    ("addx4", "a5, a3, a2"),
]
XTENSA: dict[str, Code] = {
    nvs.INIT: [
        ("entry", "a1, 48"),
        l32r("a2", "osi"),
        ("l32i.n", "a2, a2, 0"),
        ("movi", "a10, 104"),
        ("l32i", "a2, a2, 0x170"),
        ("callx8", "a2"),
        l32r("a3", "cfg"),
        ("s32i.n", "a10, a3, 0"),
        ("beqz.n", "a10, @end"),
        *xtensa_item("opmode", 0, 0, 1, 0, 4, 1),
        l32r("a2", "menu"),
        ("l32i.n", f"a2, a2, {SOFTAP_OFFSET}"),
        ("beqz.n", "a2, @ssid"),
        *xtensa_item("opmode", 0, 0, 1, 0, 4, 2),
        ("movi.n", "a2, 0", "@ssid"),
        *xtensa_item("ssid", 1, 7, 36, 0, 0, 0, value="value4"),
        ("retw.n", "", "@end"),
    ],
    nvs.ITEM_INIT: [*XTENSA_TABLE, ("s8i", "a4, a5, 32"), ("retw.n", "")],
    "wifi_nvs_init": [
        ("entry", "a1, 32"),
        *xtensa_call(nvs.INIT),
        *xtensa_call(nvs.DEINIT),
        ("retw.n", ""),
    ],
    nvs.DEINIT: [
        *XTENSA_TABLE,
        ("mov.n", "a10, a2"),
        ("callx8", "a8"),
        ("retw.n", ""),
    ],
    "wifi_nvs_set": [
        *XTENSA_TABLE,
        ("l32i.n", "a2, a5, 48"),
        ("s8i", "a11, a2, 0"),
        ("mov.n", "a11, a5"),
        ("callx8", "a8"),
        ("mov.n", "a11, a5"),
        *xtensa_call("memcpy"),
        ("retw.n", ""),
    ],
    "wifi_nvs_load": [*XTENSA_TABLE, ("l8ui", "a14, a5, 32"), ("retw.n", "")],
    "wifi_nvs_compare_cfg_diff": [*XTENSA_TABLE, ("retw.n", "")],
}


class FakeObjdump:
    """Prints functions like objdump: 4 bytes per instruction, on Xtensa after the constants it loads."""

    def __init__(self, functions: dict[str, Code]) -> None:
        self.functions = functions
        self.xtensa = any(c[0] == "entry" for f in functions.values() for c in f)
        self.start = 4 * len(XTENSA_LITERALS) if self.xtensa else 0

    def __call__(self, *args: str) -> str:
        return getattr(self, args[0][1:])()

    def t(self) -> str:
        symbols = SYMBOLS | {f: (f".text.{f}", self.start) for f in self.functions}
        return "SYMBOL TABLE:\n" + "".join(
            f"{place:08x} g     O {section}\t00000004 {name}\n"
            for name, (section, place) in symbols.items()
        )

    def r(self) -> str:
        out = ""
        for name, code in self.functions.items():
            section = f".text.{name}"
            out += f"\nRELOCATION RECORDS FOR [{section}]:\nOFFSET   TYPE              VALUE\n"
            used = {c[3] for c in code if len(c) == 4}
            for i, (key, symbol) in enumerate(XTENSA_LITERALS.items()):
                if f"literal:{key}" in used:
                    out += f"{4 * i:08x} R_XTENSA_32       {symbol}\n"
            for i, instruction in enumerate(code):
                if len(instruction) != 4:
                    continue
                *_, kind, symbol = instruction
                if symbol.startswith("literal:"):
                    place = 4 * list(XTENSA_LITERALS).index(symbol[len("literal:") :])
                    symbol = f"{section}+0x{place:08x}" if place else section
                out += f"{self.start + 4 * i:08x} {kind:17} {symbol}\n"
        return out

    def s(self) -> str:
        literals = b"".join(
            XTENSA_ADDENDS.get(key, 0).to_bytes(4, "little") for key in XTENSA_LITERALS
        )
        sections = SECTION_DATA | {
            f".text.{f}": literals[: self.start] + bytes(4 * len(c))
            for f, c in self.functions.items()
        }
        out = ""
        for name, data in sections.items():
            out += f"Contents of section {name}:\n"
            for i in range(0, len(data), 16):
                row = data[i : i + 16]
                words = " ".join(row[j : j + 4].hex() for j in range(0, len(row), 4))
                out += f" {i:04x} {words:35}  {'.' * len(row)}\n"
        return out

    def d(self) -> str:
        out = ""
        for name, code in self.functions.items():
            labels = {
                c[2]: self.start + 4 * i for i, c in enumerate(code) if len(c) == 3
            }
            out += f"\nDisassembly of section .text.{name}:\n\n{self.start:08x} <{name}>:\n"
            for i, (op, args, *_) in enumerate(code):
                args = re.sub(
                    r"@\w+", lambda m, labels=labels: f"{labels[m[0]]:x} <x>", args
                )
                out += f"{self.start + 4 * i:4x}:\t00000013          \t{op}\t{args}\n"
        return out


@pytest.mark.parametrize(
    "functions", [pytest.param(RISCV, id="riscv"), pytest.param(XTENSA, id="xtensa")]
)
@pytest.mark.parametrize(("softap", "mode"), [(False, 1), (True, 2)])
def test_reads_table(functions: dict[str, Code], softap: bool, mode: int) -> None:
    """Both architectures give the same table; the default mode follows access point support."""
    source = nvs.make_source(FakeObjdump(functions), softap)
    assert (
        "extern const NvsEntry NVS_TABLE[] = {\n"
        f'    {{"opmode", 0, 0, 1, 0, 4, {mode}, s_wifi_nvs + 0}},\n'
        '    {"sta.ssid", 1, 7, 36, 0, 0, 0, s_wifi_nvs + 4},\n'
        "};\n"
        "extern const size_t NVS_TABLE_SIZE = 2;\n"
    ) in source


def init_with(*items: Code) -> dict[str, Code]:
    code = [
        *RISCV_INIT_START,
        *(c for item in items for c in item),
        ("ret", "", "@end"),
    ]
    return {nvs.INIT: code}


OPMODE = riscv_item(".LC1", 0, 0, 1, 0, 4, 1)


@pytest.mark.parametrize(
    ("changed", "error"),
    [
        pytest.param(
            init_with(OPMODE), "1 entries do not fill 104 bytes", id="entry missing"
        ),
        pytest.param(
            init_with(OPMODE, riscv_item(".LC2", 2, 7, 36, 0, 0, 0)),
            "2 entries do not fill",
            id="number skipped",
        ),
        pytest.param(
            init_with(OPMODE, [("mul", "a5,a5,a4")], RISCV_SSID),
            "unknown instruction mul",
            id="unknown instruction",
        ),
        pytest.param(
            init_with(OPMODE, riscv_call("wifi_log"), RISCV_SSID),
            "call of wifi_log",
            id="unknown call",
        ),
        pytest.param(
            init_with(
                OPMODE,
                [*riscv_address("a5", "g_wifi_menuconfig"), ("sw", "a5,0(a5)")],
                RISCV_SSID,
            ),
            "store to",
            id="other store",
        ),
        pytest.param(
            init_with(OPMODE, riscv_item(".LC2", 1, 7, 36, 0, 0x10000, 0)),
            "entry 1 does not fit",
            id="number too large",
        ),
        pytest.param(
            init_with(OPMODE, riscv_item(".LC2", 1, 7, 36, 0, 0, 0, value="g_ic")),
            "entry 1 points outside",
            id="value elsewhere",
        ),
        pytest.param(
            init_with(OPMODE, [("j", "@loop", "@loop")]), "does not end", id="endless"
        ),
        pytest.param(
            {"wifi_nvs_new": [*RISCV_TABLE, ("ret", "")]}, "used by", id="new user"
        ),
        pytest.param({"wifi_nvs_load": [("ret", "")]}, "used by", id="user gone"),
        pytest.param(
            {"wifi_nvs_new": [*riscv_call(nvs.DEINIT), ("ret", "")]},
            "wifi_nvs_deinit is called by",
            id="freed elsewhere",
        ),
        pytest.param(
            {"wifi_nvs_new": [*riscv_call(nvs.ITEM_INIT), ("ret", "")]},
            "wifi_nvs_cfg_item_init is called by",
            id="changed elsewhere",
        ),
    ],
)
def test_rejects_other_driver(changed: dict[str, Code], error: str) -> None:
    """A library that does anything new is refused, so the table stays in RAM."""
    with pytest.raises(nvs.TableError, match=error):
        nvs.make_source(FakeObjdump(RISCV | changed), True)


RISCV_WRITE = ("sb", "a1,33(s0)")


@pytest.mark.parametrize(
    ("base", "table", "code", "error"),
    [
        pytest.param(RISCV, RISCV_TABLE, [RISCV_WRITE], "writes to", id="riscv store"),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("addi", "a4,s0,32"), ("mv", "a3,a4"), ("sw", "zero,4(a3)")],
            "writes to",
            id="riscv store through a copy",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            # Only reached by the branch, past a return
            [("bnez", "a1,@write"), ("ret", ""), ("li", "a4,0", "@write"), RISCV_WRITE],
            "writes to",
            id="riscv store after a branch",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("jr", "a5"), RISCV_WRITE],
            "writes to",
            id="riscv store in a switch",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            # The register is clean when the loop starts and holds the table on the second round
            [
                ("li", "a4,0"),
                ("sb", "a1,0(a4)", "@loop"),
                ("mv", "a4,s0"),
                ("bnez", "a1,@loop"),
            ],
            "writes to",
            id="riscv store in a loop",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("mv", "a0,s0"), *riscv_call("memset")],
            "passes the table to",
            id="riscv memset",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("mv", "a1,s0"), *riscv_call("wifi_nvs_fix")],
            "passes the table to wifi_nvs_fix",
            id="riscv new function",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [
                ("mv", "a1,s0"),
                ("auipc", "t1,0x0", "R_RISCV_CALL", "wifi_nvs_fix"),
                ("jr", "t1"),
            ],
            "passes the table to wifi_nvs_fix",
            id="riscv new function as the last call",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("mv", "a2,s0"), ("jalr", "a4")],
            "passes the table to None",
            id="riscv other argument",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("amoadd.w", "a5,a4,(s0)")],
            "unknown instruction amoadd.w",
            id="riscv atomic",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            # Looks like a branch
            [("bset", "a5,s0,a4")],
            "unknown instruction bset",
            id="riscv bit set",
        ),
        pytest.param(
            XTENSA,
            XTENSA_TABLE,
            [("mov.n", "a11, a5"), *xtensa_call("wifi_nvs_fix")],
            "passes the table to wifi_nvs_fix",
            id="xtensa new function",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("sw", "s0,8(sp)")],
            "stores the table's address",
            id="riscv address kept",
        ),
        pytest.param(
            RISCV,
            RISCV_TABLE,
            [("sw", "a0,0(a5)", "R_RISCV_LO12_S", ".LANCHOR2")],
            "stores the table's address",
            id="riscv pointer changed",
        ),
        pytest.param(
            XTENSA,
            XTENSA_TABLE,
            [("s8i", "a4, a5, 33")],
            "writes to",
            id="xtensa store",
        ),
        pytest.param(
            XTENSA,
            XTENSA_TABLE,
            [("mov.n", "a10, a5"), ("callx8", "a8")],
            "passes the table to",
            id="xtensa call",
        ),
        pytest.param(
            XTENSA,
            XTENSA_TABLE,
            [
                ("moveqz", "a4, a5, a6"),
                ("moveqz", "a4, a7, a6"),
                ("s32i.n", "a7, a4, 0"),
            ],
            "writes to",
            id="xtensa conditional move",
        ),
    ],
)
def test_rejects_writes(
    base: dict[str, Code], table: Code, code: Code, error: str
) -> None:
    """Flash cannot be written, so no function may write to the table."""
    changed = {
        "wifi_nvs_load": [*table, *code, (("ret", "retw.n")[base is XTENSA], "")]
    }
    with pytest.raises(nvs.TableError, match=error):
        nvs.make_source(FakeObjdump(base | changed), True)


def run_main(
    tmp_path: Path, functions: dict[str, Code], softap: str = "y"
) -> tuple[int, Path]:
    dump = FakeObjdump(functions)
    output = tmp_path / "table.cpp"

    def run(command: list[str], **kwargs: object) -> CompletedProcess[str]:
        assert (command[0], command[-1]) == ("objdump", "lib.a")
        text = dump(*command[1:-1])
        return CompletedProcess(
            command,
            0,
            "In archive lib.a:\n\nother.o:     file format elf32-littleriscv\n\n"
            f"\n{nvs.MEMBER}:     file format elf32-littleriscv\n\n{text}"
            "\nlast.o:     file format elf32-littleriscv\n\n",
        )

    with (
        patch.object(nvs.subprocess, "run", run),
        patch.object(nvs.sys, "argv", ["", "objdump", "lib.a", softap, str(output)]),
    ):
        return nvs.main(), output


@pytest.mark.parametrize("softap", ["", "y"])
def test_main(tmp_path: Path, softap: str) -> None:
    """The arguments CMake passes give a source file, made from the right object of the library."""
    result, output = run_main(tmp_path, RISCV, softap)
    assert result == 0
    assert output.read_text() == nvs.make_source(FakeObjdump(RISCV), softap == "y")


def test_main_keeps_unchanged_file(tmp_path: Path) -> None:
    """Another CMake run with the same library must not make the firmware link again."""
    _, output = run_main(tmp_path, RISCV)
    os.utime(output, (1, 1))
    run_main(tmp_path, RISCV)
    assert output.stat().st_mtime == 1
    run_main(tmp_path, RISCV, "")
    assert output.stat().st_mtime != 1


@pytest.mark.parametrize(
    "functions",
    [
        pytest.param(RISCV | {"wifi_nvs_load": [("ret", "")]}, id="refused"),
        pytest.param({}, id="no such code"),
    ],
)
def test_main_reports_failure(
    tmp_path: Path, functions: dict[str, Code], capsys: pytest.CaptureFixture[str]
) -> None:
    """CMake gets one line and a failure, and no source file is left behind."""
    result, output = run_main(tmp_path, functions)
    assert result == 1
    assert "Error: " in capsys.readouterr().out
    assert not output.exists()
