"""Tests for the script that reads the Wi-Fi driver's settings table from its library."""

from collections.abc import Callable
from subprocess import CompletedProcess
from unittest.mock import patch

import pytest

from esphome.components.esp32_wifi import make_nvs_table as nvs

# Shortened objdump output, with ~ for a tab. The driver sets the mode, then again when there is no access point support,
# then an entry with a number that the names are not sorted by.
RISCV = """
ieee80211_nvs.o:     file format elf32-littleriscv

Disassembly of section .text.wifi_nvs_cfg_init:

00000000 <wifi_nvs_cfg_init>:
   0:~1141                ~addi~sp,sp,-16
   4:~6505                ~lui~a0,0x1
   6:~27c50513          ~addi~a0,a0,636 # 127c <.L11+0x450>
   a:~9782                ~jalr~a5
   c:~c008                ~sw~a0,0(s0)
   e:~000004b7          ~lui~s1,0x0
~~~e: R_RISCV_HI20~g_wifi_nvs
  12:~4781                ~li~a5,0
  14:~00048893          ~mv~a7,s1
  16:~4701                ~li~a4,0
  18:~4809                ~li~a6,2
  1a:~4685                ~li~a3,1
  1c:~4601                ~li~a2,0
  1e:~4581                ~li~a1,0
  20:~00000097          ~auipc~ra,0x0
~~~20: R_RISCV_CALL~wifi_nvs_cfg_item_init
  24:~000080e7          ~jalr~ra # 20 <.L10+0x20>
  28:~e119                ~bnez~a0,2e <.L12>
  2a:~4805                ~li~a6,1
  2c:~00000097          ~auipc~ra,0x0
~~~2c: R_RISCV_CALL~wifi_nvs_cfg_item_init

0000002e <.L12>:
  30:~67c1                ~lui~a5,0x10
  32:~17fd                ~addi~a5,a5,-1 # ffff <.L11+0xf1d3>
  34:~02a00693          ~li~a3,42
  38:~00269693          ~slli~a3,a3,0x2
  3a:~2a048893          ~addi~a7,s1,672
  3c:~577d                ~li~a4,-1
  3e:~4589                ~li~a1,2
  40:~00000097          ~auipc~ra,0x0
~~~40: R_RISCV_CALL~wifi_nvs_cfg_item_init
  44:~862a                ~mv~a2,a0
  46:~4585                ~li~a1,1
  48:~00000317          ~auipc~t1,0x0
~~~48: R_RISCV_CALL~wifi_nvs_cfg_item_init
""".replace("~", "\t")
RISCV_ROWS = [
    '{"sta.ssid", 1, 0, 168, -1, 65535, 1, s_wifi_nvs + 672},',
    '{"sta.auth", 2, 0, 168, -1, 65535, 1, s_wifi_nvs + 672},',
]

XTENSA = """
ieee80211_nvs.o:     file format elf32-xtensa-le

Disassembly of section .text.wifi_nvs_cfg_init:

00000000 <wifi_nvs_cfg_init-0x470>:
~...
~~~0: R_XTENSA_32~.bss.g_wifi_nvs_cfg
~~~4: R_XTENSA_32~s_wifi_nvs
~~~8: R_XTENSA_32~s_wifi_nvs+0x90
~~~c: R_XTENSA_32~.rodata.wifi_nvs_cfg_init.str1.1
  10:~ffff      ~.short~0xffff
     470:~006136        ~entry~a1, 48
     473:~fee331        ~l32r~a3, 0 <wifi_nvs_cfg_init-0x470> (0 <wifi_nvs_cfg_init-0x470>)
~~~473: R_XTENSA_SLOT0_OP~.text.wifi_nvs_cfg_init
     476:~0328      ~l32i.n~a2, a3, 0
     4d0:~fed031        ~l32r~a3, 4 <wifi_nvs_cfg_init-0x46c> (0 <wifi_nvs_cfg_init-0x470>)
~~~4d0: R_XTENSA_SLOT0_OP~.text.wifi_nvs_cfg_init+0x4
     4d3:~280c      ~movi.n~a8, 2
     4d5:~1139      ~s32i.n~a3, a1, 4
     4d7:~0189      ~s32i.n~a8, a1, 0
     4d9:~02fd      ~mov.n~a15, a2
     4db:~02ed      ~mov.n~a14, a2
     4dd:~1d0c      ~movi.n~a13, 1
     4df:~02cd      ~mov.n~a12, a2
     4e1:~02bd      ~mov.n~a11, a2
     4e3:~ff8c81        ~l32r~a8, 2fc <wifi_nvs_cfg_init-0x174> (0 <wifi_nvs_cfg_init-0x470>)
~~~4e3: R_XTENSA_SLOT0_OP~.text.wifi_nvs_cfg_init+0x2fc
~~~4e3: R_XTENSA_ASM_EXPAND~wifi_nvs_cfg_item_init
     4e6:~0008e0        ~callx8~a8
     4e9:~180c      ~movi.n~a8, 1
     4eb:~0189      ~s32i.n~a8, a1, 0
     4ed:~02bd      ~mov.n~a11, a2
     4ef:~ff8c81        ~l32r~a8, 300 <wifi_nvs_cfg_init-0x170> (0 <wifi_nvs_cfg_init-0x470>)
~~~4ef: R_XTENSA_ASM_EXPAND~wifi_nvs_cfg_item_init
     4f2:~0008e0        ~callx8~a8
     4f5:~fed031        ~l32r~a3, 8 <wifi_nvs_cfg_init-0x468> (0 <wifi_nvs_cfg_init-0x470>)
     4f8:~1139      ~s32i.n~a3, a1, 4
     4fa:~2b0c      ~movi.n~a11, 2
     4fc:~10faf2        ~addi~a15, a10, 16
     4ff:~20eaa0        ~or~a14, a10, a10
     500:~140c      ~movi.n~a4, 1
     502:~11d4e0        ~slli~a13, a4, 2
     505:~ff8c81        ~l32r~a8, 304 <wifi_nvs_cfg_init-0x16c> (0 <wifi_nvs_cfg_init-0x470>)
~~~505: R_XTENSA_ASM_EXPAND~wifi_nvs_cfg_item_init
     508:~fed0f1        ~l32r~a15, 10 <wifi_nvs_cfg_init-0x460> (ffff <wifi_nvs_cfg_init+0xfb8f>)
     50b:~1b0c      ~movi.n~a11, 1
     50d:~ff8c81        ~l32r~a8, 308 <wifi_nvs_cfg_init-0x168> (0 <wifi_nvs_cfg_init-0x470>)
~~~50d: R_XTENSA_ASM_EXPAND~wifi_nvs_cfg_item_init
""".replace("~", "\t")
XTENSA_ROWS = [
    '{"sta.ssid", 1, 0, 4, 0, 65535, 1, s_wifi_nvs + 144},',
    '{"sta.auth", 2, 0, 4, 0, 16, 1, s_wifi_nvs + 144},',
]

NAMES = """
ieee80211_nvs.o:     file format elf32-little

Contents of section .rodata.wifi_nvs_cfg_init.str1.4:
 0000 6f706d6f 64650000 7374612e 61757468  opmode..sta.auth
 0010 00000000 7374612e 73736964 00        ....sta.ssid.
"""


def fake_dump(code: str, names: str = NAMES) -> Callable[..., str]:
    """Return a function that gives the text of each of the two objdump runs."""
    suffix = 1 if code is XTENSA else 4
    texts = {
        ("-dr", "-j", ".text.wifi_nvs_cfg_init"): code,
        ("-s", "-j", f".rodata.wifi_nvs_cfg_init.str1.{suffix}"): names,
    }
    return lambda *args: texts[args]


@pytest.mark.parametrize(
    ("code", "rows"),
    [
        pytest.param(RISCV, RISCV_ROWS, id="riscv"),
        pytest.param(XTENSA, XTENSA_ROWS, id="xtensa"),
    ],
)
@pytest.mark.parametrize(("softap", "mode"), [(True, 2), (False, 1)])
def test_table(code: str, rows: list[str], softap: bool, mode: int) -> None:
    """Entries come in the order of their numbers; only access point support changes one of them."""
    source = nvs.make_source(fake_dump(code), softap)
    lines = [line.strip() for line in source.splitlines()]
    assert lines[lines.index("extern const WifiSetting NVS_TABLE[] = {") + 1 :][:4] == [
        f'{{"opmode", 0, 0, 1, 0, 0, {mode}, s_wifi_nvs + 0}},',
        *rows,
        "};",
    ]
    assert "extern const size_t NVS_TABLE_SIZE = 3;" in lines


def test_names_must_match() -> None:
    """A name that is missing would give all entries after it a wrong one."""
    names = NAMES.replace("0010 00000000", "0010 5f5f5f5f")
    with pytest.raises(ValueError, match="zip"):
        nvs.make_source(fake_dump(RISCV, names), True)


@pytest.mark.parametrize(
    ("code", "names"),
    [
        pytest.param("", "", id="no-settings"),
        pytest.param(RISCV.replace("a7,s1\n", "a7,s5\n"), NAMES, id="unknown-value"),
        pytest.param(
            RISCV.replace("li\ta1,1\n", "mv\ta1,s5\n"), NAMES, id="unknown-number"
        ),
    ],
)
def test_unreadable_settings(code: str, names: str) -> None:
    """The build then leaves the table in RAM."""
    with pytest.raises(ValueError, match="could not be read"):
        nvs.make_source(fake_dump(code, names), False)


@pytest.mark.parametrize(("option", "softap"), [("y", True), ("", False)])
def test_main(capsys: pytest.CaptureFixture[str], option: str, softap: bool) -> None:
    """The arguments that CMake passes print the source."""
    dump = fake_dump(RISCV)

    def run(command: list[str], **kwargs: object) -> CompletedProcess[str]:
        assert (command[0], command[-1]) == ("objdump", "lib.a")
        return CompletedProcess(command, 0, dump(*command[1:-1]))

    with (
        patch.object(nvs.subprocess, "run", run),
        patch.object(nvs.sys, "argv", ["", "objdump", "lib.a", option]),
    ):
        nvs.main()
    assert capsys.readouterr().out == nvs.make_source(dump, softap) + "\n"
