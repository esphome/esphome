"""Tests for script/check_esp32_wifi_libraries.py."""

from collections.abc import Callable
from functools import partial
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "script"))

import check_esp32_wifi_libraries as check  # noqa: E402

import esphome.config_validation as cv  # noqa: E402

OLD = "6.1.1"
NEW = "6.1.2"


def section(name: str, *lines: str) -> str:
    return "\n".join(
        [f"Disassembly of section .text.{name}:", "", f"00000000 <{name}>:", *lines, ""]
    )


def ins(text: str) -> str:
    return f"   4:\t00a5a023          \t{text}"


def reloc(text: str) -> str:
    return f"\t\t\t4: {text}"


RISCV = {
    "init": "li\ta1,88",
    "load": "lw\ta5,0(a4)",
    "count": "li\ta5,88",
    "jump": "beq\ta0,a1,1c <.L1>",
    "symbol": "R_RISCV_HI20\t.LANCHOR5",
}
XTENSA = {
    "init": "movi.n\ta11, 88",
    "load": "l32i.n\ta8, a9, 0",
    "count": "movi.n\ta8, 88",
    "jump": "beq\ta10, a11, 1c <wifi_nvs_set+0x1c>",
    "symbol": "R_XTENSA_SLOT0_OP\t.literal.wifi_nvs_load",
}
HASH_CHANGED = "+++ all of wifi_nvs_cfg_init"
POINTER = ".bss.g_wifi_nvs_cfg 00000004  00000000"


def dump(
    code: dict[str, str] = RISCV,
    labels: tuple[str, str] = (".L1", ".L2"),
    pointer: str = POINTER,
    other_pointer: str = "",
    limits: str = "58000000",
    names: str = "6f706d6f",
    callback: str = "wifi_nvs_check",
    pool: str = "44040000",
    pool_pointer: str = "wifi_nvs_commit",
    init_pool: str = "51040000",
    other_callback: str = "wifi_start",
    extra: str = "",
    last: str = "li\ta3,2",
    limit: str = "bltu\ta3,s1,1c <.L1>",
    init_string: str = "00000008",
    label: str = ".text.wifi_nvs_set",
    string: str = "00000008",
    anchor: str = ".data.g_wifi_nvs",
    **changed: str,
) -> str:
    """Return what objdump prints for a library with the settings code between two other files."""
    code = code | changed
    return "\n".join(
        [
            "In archive libnet80211.a:",
            "ieee80211.o:     file format elf32-little",
            f" 20 {other_pointer}",
            section("other", ins("not read")),
            "ieee80211_nvs.o:     file format elf32-little",
            f" 20 {pointer}",
            "SYMBOL TABLE:",
            f"00000000 l       {anchor}\t00000000 .LANCHOR5",
            "00000000 g     O .bss.s_wifi_nvs\t000005cc s_wifi_nvs",
            f"{string} l       .rodata.wifi_nvs_set.str1.4\t00000000 .LC91",
            f"{init_string} l       .rodata.wifi_nvs_cfg_init.str1.4\t00000000 .LC1",
            f"{string} l       {label}\t00000000 .L1",
            "Contents of section .text.wifi_nvs_set:",
            " 0000 00000000 not compared",
            "Contents of section .rodata.wifi_nvs_cfg_init.str1.4:",
            f" 0000 {names}",
            "Contents of section .rodata.wifi_nvs_set:",
            f" 0000 {limits}",
            "Contents of section .literal.wifi_nvs_set:",
            f" 0000 {pool} 00000000",
            "Contents of section .literal.wifi_nvs_cfg_init:",
            f" 0000 {init_pool}",
            "RELOCATION RECORDS FOR [.data.g_wifi_nvs]:",
            f"00000000 R_32  {callback}",
            "RELOCATION RECORDS FOR [.literal.wifi_nvs_set]:",
            f"00000004 R_XTENSA_32  {pool_pointer}",
            section("wifi_nvs_cfg_init", ins(code["count"]), ins(code["init"])),
            section("wifi_nvs_cfg_item_init", ins(last), ins("mv\ts0,a1"), ins(limit)),
            section(
                "wifi_nvs_load",
                ins("ret"),
                reloc(code["symbol"]),
                ins(code["load"]),
            ),
            section(
                "wifi_nvs_set",
                ins(code["count"]),
                ins(code["jump"]),
                f"0000001c <{labels[0]}>:",
                f"00000020 <{labels[1]}>:",
                "\t...",
            ),
            extra,
            "ieee80211_output.o:     file format elf32-little",
            "RELOCATION RECORDS FOR [.data.callbacks]:",
            f"00000000 R_32  {other_callback}",
            section("last", ins("not read")),
        ]
    )


TITLES = {
    "-dr": "Disassembly of",
    "-r": "RELOCATION RECORDS",
    "-s": "Contents of",
    "-h": "none",
    "-t": "SYMBOL TABLE",
}


def objdump(text: str, option: str, *_: str) -> str:
    """Return the sections that objdump prints with this option."""
    lines = []
    keep = True
    for line in text.splitlines():
        if line.startswith(tuple(TITLES.values())):
            keep = line.startswith(TITLES[option])
        elif "file format" in line:
            keep = True
        if keep:
            lines.append(line)
    return "\n".join(lines)


def read(text: str) -> dict[str, list[str]]:
    return check.read_code(partial(objdump, text))


@pytest.mark.parametrize(
    ("new", "changed"),
    [
        pytest.param({}, "", id="same"),
        pytest.param({"load": "lw\ta5,0(a4) # 90 <.L9>"}, "", id="comment"),
        pytest.param({"jump": "beq\ta0,a1,2c <.L1>"}, "", id="moved-target"),
        pytest.param(
            {"jump": "beq\ta0,a1,1c <.L8>", "labels": (".L8", ".L9")},
            "",
            id="renumbered-labels",
        ),
        pytest.param(
            {"init": "li\ta1,88\n" + ins("li\ta1,89")}, HASH_CHANGED, id="setting"
        ),
        pytest.param({"names": "6f706d6f64650000"}, HASH_CHANGED, id="setting-name"),
        pytest.param(
            {"jump": "beq\ta0,a1,1c <.L2>"}, "+beq\ta0,a1,<.L#1>", id="other-target"
        ),
        pytest.param(
            {"jump": "call8\t1c <write>"}, "+call8\t<write>", id="named-target"
        ),
        pytest.param({"count": "li\ta5,90"}, "+li\ta5,90", id="number"),
        pytest.param({"load": "lw\ta5,44(a4)"}, "+lw\ta5,44(a4)", id="offset"),
        pytest.param({"load": ".word\t0x7"}, "+.word\t0x7", id="unknown-code"),
        pytest.param({"init": "sw\ta1,0(a2)"}, "+sw\ta1,N(a2)", id="init"),
        pytest.param({"load": "sw\ta5,0(a4)"}, "+sw\ta5,0(a4)", id="store"),
        pytest.param({"load": "lw\ta5,0(a3)"}, "+lw\ta5,0(a3)", id="register"),
        pytest.param(
            {"symbol": "R_RISCV_HI20\t.LANCHOR2"},
            "+R_RISCV_HI20\t.LANCHOR2",
            id="variable",
        ),
        pytest.param(
            {"anchor": ".bss.g_wifi_nvs_cfg"},
            "+00000000 l       .bss.g_wifi_nvs_cfg\t00000000 .LANCHOR5",
            id="variable-of-the-name",
        ),
        pytest.param(
            {"symbol": "R_RISCV_HI20\t.LC2"}, "+R_RISCV_HI20\t.LC2", id="constant"
        ),
        pytest.param(
            {"string": "0000000c"},
            "+0000000c l       .rodata.wifi_nvs_set.str1.4\t00000000 .LC91",
            id="place-of-a-name",
        ),
        pytest.param({"limits": "5a000000"}, "+ 0000 5a000000", id="data"),
        pytest.param(
            {"callback": "wifi_nvs_write"},
            "+00000000 R_32  wifi_nvs_write",
            id="callback",
        ),
        pytest.param(
            {"extra": section("wifi_nvs_new", ins("ret"))}, "+ret", id="function"
        ),
        pytest.param({"extra": "something new"}, "+something new", id="unknown-line"),
    ],
)
def test_compare(new: dict[str, str | tuple[str, str]], changed: str) -> None:
    """Only places and the numbering of labels may differ."""
    changes = check.compare(read(dump()), read(dump(**new)))
    assert (changed in changes) if changed else not changes


@pytest.mark.parametrize(
    ("new", "changed"),
    [
        pytest.param({}, "", id="same"),
        pytest.param(
            {"init": "movi.n\ta11, 88\n" + ins("movi\ta11, 0x100")},
            "+movi\ta11, N",
            id="longer-number",
        ),
        pytest.param(
            {"init": "movi.n\ta11, 88\n" + ins("movi.n\ta11, 89")},
            HASH_CHANGED,
            id="setting",
        ),
        pytest.param({"count": "movi.n\ta8, 90"}, "+movi.n\ta8, 90", id="number"),
        pytest.param({"load": "l32i.n\ta8, a9, 4"}, "+l32i.n\ta8, a9, 4", id="offset"),
        pytest.param({"load": "s32i.n\ta8, a9, 0"}, "+s32i.n\ta8, a9, 0", id="store"),
        pytest.param(
            {
                "load": "l32r\ta8, 4 <wifi_nvs_load-0x8> (1203130 <wifi_nvs_cfg_init+0x12>)"
            },
            "+l32r\ta8, <wifi_nvs_load-0x8>",
            id="literal",
        ),
        pytest.param(
            {"extra": section("wifi_nvs_x", "   4:\t0120313c \t")},
            "+0120313c",
            id="literal-value",
        ),
        pytest.param({"pool": "45040000"}, "+ 0000 45040000 00000000", id="pool-value"),
        pytest.param(
            {"pool_pointer": "wifi_nvs_write"},
            "+00000004 R_XTENSA_32  wifi_nvs_write",
            id="pool-pointer",
        ),
        pytest.param({"init_pool": "7d040000"}, HASH_CHANGED, id="init-pool"),
        pytest.param(
            {"jump": "beq\ta10, a11, 20 <wifi_nvs_set+0x20>"},
            "+beq\ta10, a11, <wifi_nvs_set+0x20>",
            id="other-target",
        ),
        pytest.param(
            {"symbol": "R_XTENSA_SLOT0_OP\twifi_nvs_write"},
            "+R_XTENSA_SLOT0_OP\twifi_nvs_write",
            id="call",
        ),
    ],
)
def test_compare_xtensa(new: dict[str, str], changed: str) -> None:
    """The same for the other instruction set, which has no labels in the code."""
    changes = check.compare(read(dump(XTENSA)), read(dump(XTENSA, **new)))
    assert (changed in changes) if changed else not changes


@pytest.mark.parametrize("kind", ["R_XTENSA_32", "R_RISCV_32"])
@pytest.mark.parametrize("function", ["wifi_nvs_set", "wifi_nvs_cfg_init"])
def test_pointer_moved_between_the_instructions(kind: str, function: str) -> None:
    """A pointer that moves is loaded by other code."""
    old, new = (
        read(
            dump(XTENSA).replace(
                f"00000000 <{function}>:",
                f"00000000 <{function}>:\n\t...\n\t\t\t{place}: {kind}\twifi_log",
            )
        )
        for place in ("0", "4")
    )
    assert check.compare(old, new)


@pytest.mark.parametrize("target", ["1c <.L1>", "20 <.L2>"])
def test_order_in_the_function_that_makes_the_table(target: str) -> None:
    """The same lines in another order, or with another jump target, are a change."""
    labels = "\n0000001c <.L1>:\n00000020 <.L2>:"
    code = [ins("li\ta1,88"), ins("bnez\ta0,1c <.L1>"), ins("ret")]
    old = dump(init="\n".join(code)[len(ins("")) :] + labels)
    code[1] = ins(f"bnez\ta0,{target}")
    new = dump(init="\n".join(reversed(code))[len(ins("")) :] + labels)
    assert HASH_CHANGED in check.compare(read(old), read(new))


def test_other_place_of_a_name() -> None:
    """A name for data, also a numbered one, and a string of the function that makes the table; no jump target."""
    same = {"string": "00000010"}
    assert ".L1" not in "".join(check.compare(read(dump()), read(dump(**same))))
    old, new = (
        read(dump(label=".rodata.wifi_nvs_set", string=place))
        for place in ("00000008", "00000010")
    )
    assert any(line.endswith(" .L1") for line in check.compare(old, new))
    assert HASH_CHANGED in check.compare(
        read(dump()), read(dump(init_string="00000004"))
    )


def test_function_with_a_longer_name_is_compared() -> None:
    """Only the names of its sections start the same, and a person has to see the lines."""
    old, new = (
        read(
            dump(
                extra="RELOCATION RECORDS FOR [.literal.wifi_nvs_cfg_init_by_mode]:\n"
                f"00000000 R_XTENSA_32  {callback}"
            )
        )
        for callback in ("wifi_nvs_check", "wifi_nvs_write")
    )
    assert "+00000000 R_XTENSA_32  wifi_nvs_write" in check.compare(old, new)


@pytest.mark.parametrize(
    "library",
    [
        dump(
            extra="other.o:     file format elf32-little\n"
            "RELOCATION RECORDS FOR [.text.other]:\n"
            "00000000 R_RISCV_CALL_PLT  wifi_nvs_cfg_item_init"
        ),
        dump(other_callback="wifi_nvs_cfg_item_init"),
        dump(other_callback="g_wifi_nvs_cfg"),
        dump(other_callback="wifi_settings").replace(
            "SYMBOL TABLE:",
            "SYMBOL TABLE:\n"
            "00000000 g     O .bss.g_wifi_nvs_cfg\t00000004 .hidden wifi_settings",
        ),
    ],
    ids=["call", "callback", "table", "other-name"],
)
def test_table_used_by_another_file(library: str) -> None:
    """That would write to the flash after the driver was pointed at it."""
    with pytest.raises(ValueError, match="another file"):
        read(library)


CHIPS = ("esp32", "esp32c3")
UNTOUCHED = "CHECKED_LIBRARIES = {\n}\n"


def library_hashes(root: Path, version: str) -> dict[str, str]:
    return {
        c.upper(): check.library_hash(check.library_path(root / version, c))
        for c in CHIPS
    }


@pytest.fixture
def installs() -> list[str]:
    """The ESP-IDF versions that the script asked for."""
    return []


@pytest.fixture
def output(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, installs: list[str]
) -> Path:
    """Set up two ESP-IDF versions with the same libraries, the older one listed."""
    for version in (OLD, NEW):
        for chip in CHIPS:
            path = check.library_path(tmp_path / version, chip)
            path.parent.mkdir(parents=True)
            path.write_text(dump(), encoding="utf-8")
    file = tmp_path / "checked_libraries.py"
    file.write_text(UNTOUCHED, encoding="utf-8")
    monkeypatch.setattr(
        check, "CHECKED_LIBRARIES", {OLD: library_hashes(tmp_path, OLD)}
    )
    monkeypatch.setattr(check, "LIBRARIES_FILE", file)
    monkeypatch.setattr(check, "VARIANTS", ["ESP32", "ESP32C3", "ESP32H2"])
    monkeypatch.setattr(
        check.framework,
        "check_esp_idf_install",
        lambda version: installs.append(version) or (tmp_path / version, None),
    )
    monkeypatch.setattr(check, "find_objdump", lambda idf, target: "objdump")
    monkeypatch.setattr(
        check,
        "run_objdump",
        lambda tool, library, *args: objdump(library.read_text("utf-8"), *args),
    )
    monkeypatch.setattr(
        check, "make_source", lambda dump, softap: "NVS_TABLE_SIZE = 3;"
    )
    return file


def replace_library(output: Path, version: str, text: str) -> None:
    path = check.library_path(output.parent / version, "esp32c3")
    path.write_text(text, encoding="utf-8")


def listed(output: Path) -> dict[str, dict[str, str]]:
    names = {}
    exec(output.read_text(encoding="utf-8"), names)  # noqa: S102
    return names["CHECKED_LIBRARIES"]


def test_version_with_the_same_code_is_added(output: Path) -> None:
    """The new version is listed with its own hashes, next to the older one."""
    replace_library(output, NEW, dump(jump="beq\ta0,a1,2c <.L1>"))
    assert check.check_version(cv.Version.parse(NEW), reviewed=False)
    assert listed(output) == {
        **check.CHECKED_LIBRARIES,
        NEW: library_hashes(output.parent, NEW),
    }


def test_changed_code_needs_a_review(
    output: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """One changed chip keeps the whole version out until a person has looked at it."""
    replace_library(output, NEW, dump(load="sw\ta5,0(a4)"))
    assert not check.check_version(cv.Version.parse(NEW), reviewed=False)
    assert output.read_text(encoding="utf-8") == UNTOUCHED
    assert "ESP32:\n    nothing changed\nESP32C3:\n    --- " in capsys.readouterr().out
    assert check.check_version(cv.Version.parse(NEW), reviewed=True)
    assert set(listed(output)) == {OLD, NEW}


def test_new_chip_needs_a_review(output: Path) -> None:
    """There is nothing to compare a new chip with."""
    del check.CHECKED_LIBRARIES[OLD]["ESP32C3"]
    assert not check.check_version(cv.Version.parse(NEW), reviewed=False)
    assert output.read_text(encoding="utf-8") == UNTOUCHED
    assert check.check_version(cv.Version.parse(NEW), reviewed=True)


def test_chips_with_the_same_changes_are_printed_together(
    output: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """Most chips have the same driver code."""
    assert check.check_version(cv.Version.parse(NEW), reviewed=False)
    assert "ESP32, ESP32C3:\n    nothing changed" in capsys.readouterr().out


@pytest.mark.parametrize(
    ("version", "library", "error"),
    [
        pytest.param(NEW, "", "table pointer", id="unreadable"),
        pytest.param(NEW, dump(pointer=""), "table pointer", id="no-pointer"),
        pytest.param(
            NEW,
            dump(pointer=".bss.g_wifi_nvs_cfg 00000008  00000000"),
            "table pointer",
            id="other-pointer",
        ),
        pytest.param(
            NEW,
            dump(pointer=f".other{POINTER}"),
            "table pointer",
            id="other-section",
        ),
        pytest.param(
            NEW,
            dump(pointer="", other_pointer=POINTER),
            "table pointer",
            id="pointer-in-another-file",
        ),
        pytest.param(
            NEW, dump(last="li\ta3,3"), "number of settings", id="setting-not-read"
        ),
        pytest.param(
            NEW,
            dump(limit="li\ta3,3\n" + ins("bltu\ta3,s1,1c <.L1>")),
            "number of settings",
            id="same-number-for-something-else",
        ),
        pytest.param(
            OLD, dump(count="li\ta5,90"), "is not the library", id="other-old-library"
        ),
        pytest.param(
            NEW,
            dump(extra=section("wifi_nvs_load", ins("ret"))),
            "two sections are called .text.wifi_nvs_load",
            id="section-twice",
        ),
    ],
)
def test_unsafe_library_is_never_added(
    output: Path, version: str, library: str, error: str
) -> None:
    """--reviewed does not cover these."""
    replace_library(output, version, library)
    with pytest.raises(ValueError, match=error):
        check.check_version(cv.Version.parse(NEW), reviewed=True)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


def test_library_without_the_settings_code() -> None:
    with pytest.raises(KeyError):
        read("")


@pytest.mark.parametrize("name", ["wifi_nvs_cfg_item_init", "wifi_settings"])
def test_table_used_by_another_library(output: Path, name: str) -> None:
    """The driver has more libraries, which are not compared."""
    replace_library(
        output,
        NEW,
        dump().replace(
            "SYMBOL TABLE:",
            "SYMBOL TABLE:\n00000000  w    O .bss.g_wifi_nvs_cfg\t00000004 wifi_settings",
        ),
    )
    library = check.library_path(output.parent / NEW, "esp32c3").with_name("libpp.a")
    library.write_bytes(b"\x7fELF\0wifi_start\0")
    assert check.check_chip(output.parent / NEW, output.parent / NEW, "esp32c3", None)
    library.write_bytes(b"\x7fELF\0" + name.encode() + b"\0")
    with pytest.raises(ValueError, match="libpp.a uses the table"):
        check.check_version(cv.Version.parse(NEW), reviewed=True)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


@pytest.mark.parametrize("name", ["wifi_init.c", "wifi_init.cpp", "wifi_init.s"])
def test_table_used_by_a_source_file(output: Path, name: str) -> None:
    """ESP-IDF builds a part of the driver from source."""
    source = output.parent / NEW / "components" / "esp_wifi" / "src" / name
    source.parent.mkdir()
    source.write_text("wifi_nvs_cfg_item_init();", encoding="utf-8")
    with pytest.raises(ValueError, match=f"{name} uses the table"):
        check.check_version(cv.Version.parse(NEW), reviewed=True)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


@pytest.fixture
def toolchains(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> tuple[Path, Path]:
    """Return the folders of the ESP-IDF toolchain and of the PATH, both empty."""
    folders = tmp_path / "idf", tmp_path / "path"
    for folder in folders:
        folder.mkdir()
    monkeypatch.setattr(
        check.framework,
        "_get_idf_tool_paths",
        lambda idf, env: ([str(folders[0])], {}),
    )
    monkeypatch.setenv("PATH", str(folders[1]))
    return folders


def add_objdump(folder: Path, prefix: str) -> str:
    tool = folder / f"{prefix}-elf-objdump{'.exe' if sys.platform == 'win32' else ''}"
    tool.touch(mode=0o755)
    return str(tool)


@pytest.mark.parametrize(
    ("target", "prefix"),
    [
        ("esp32", "xtensa-esp32"),
        ("esp32s3", "xtensa-esp32s3"),
        ("esp32c3", "riscv32-esp"),
    ],
)
def test_find_objdump(
    toolchains: tuple[Path, Path], tmp_path: Path, target: str, prefix: str
) -> None:
    """The toolchain of ESP-IDF comes first, then one on the PATH; another chip's is no use."""
    idf_folder, path_folder = toolchains
    for other in {"xtensa-esp32", "xtensa-esp32s3", "riscv32-esp"} - {prefix}:
        add_objdump(idf_folder, other)
    with pytest.raises(ValueError, match=f"no objdump for {target}"):
        check.find_objdump(tmp_path, target)
    # Windows adds the extension as PATHEXT spells it
    on_path = add_objdump(path_folder, prefix)
    assert Path(check.find_objdump(tmp_path, target)).samefile(on_path)
    from_idf = add_objdump(idf_folder, prefix)
    assert Path(check.find_objdump(tmp_path, target)).samefile(from_idf)


def test_table_that_cannot_be_made_is_never_added(
    output: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The build makes the table from the same library."""

    def fail(dump: Callable[..., str], softap: bool) -> str:
        raise KeyError("a7")

    monkeypatch.setattr(check, "make_source", fail)
    with pytest.raises(KeyError):
        check.check_version(cv.Version.parse(NEW), reviewed=True)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


def test_own_download_folder(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """The shared folder can hold a custom framework source, and must keep it."""
    monkeypatch.setenv("ESPHOME_ESP_IDF_PREFIX", str(tmp_path / "idf"))
    monkeypatch.setattr(sys, "argv", ["check", NEW])
    folders = []
    monkeypatch.setattr(
        check,
        "check_version",
        lambda version, reviewed: (
            folders.append(check.framework.get_idf_tools_path()) or True
        ),
    )
    check.main()
    assert folders == [(tmp_path / "idf_wifi_check").resolve()]


@pytest.mark.parametrize("args", [[], ["--reviewed"]])
@pytest.mark.parametrize("added", [True, False])
def test_command_line(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, args: list[str], added: bool
) -> None:
    """A refused version ends with exit code 1, and only --reviewed says that a person looked."""
    monkeypatch.setenv("ESPHOME_ESP_IDF_PREFIX", str(tmp_path / "idf"))
    monkeypatch.setattr(sys, "argv", ["check", NEW, *args])
    calls = []
    monkeypatch.setattr(
        check,
        "check_version",
        lambda version, reviewed: calls.append((version, reviewed)) or added,
    )
    assert check.main() == (0 if added else 1)
    assert calls == [(cv.Version.parse(NEW), bool(args))]


@pytest.mark.parametrize("extra", ["rc1", "beta2", "dev"])
def test_prerelease_is_never_added(
    output: Path, installs: list[str], extra: str
) -> None:
    """Its libraries differ from those of the release, and it would sort after it."""
    with pytest.raises(ValueError, match="not a release"):
        check.check_version(cv.Version.parse(f"{NEW}-{extra}"), reviewed=True)
    assert not installs
    assert output.read_text(encoding="utf-8") == UNTOUCHED


def test_file_is_what_the_script_writes() -> None:
    """The list in the repository was not edited by hand."""
    assert check.LIBRARIES_FILE.read_text(encoding="utf-8") == check.render(
        check.CHECKED_LIBRARIES
    )
