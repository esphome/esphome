"""Tests for script/check_esp32_wifi_libraries.py."""

from collections.abc import Callable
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


def dump(
    count: int = 88,
    init: str = "li\ta1,88",
    load: str = "lw\ta5,0(a4)",
    symbol: str = ".LANCHOR5",
    jump: str = "beq\ta0,a1,1c <.L1>",
    pointer: str = ".bss.g_wifi_nvs_cfg 00000004  00000000",
    extra: str = "",
) -> str:
    """Return what objdump prints for a library with the settings code between two other files."""
    return "\n".join(
        [
            "In archive libnet80211.a:",
            f" 20 {pointer}",
            "ieee80211.o:     file format elf32-littleriscv",
            section("other", ins("not read")),
            "ieee80211_nvs.o:     file format elf32-littleriscv",
            section("wifi_nvs_cfg_init", ins(f"li\ta1,{count}"), ins(init)),
            section(
                "wifi_nvs_load",
                ins("lui\ta4,0x0"),
                reloc(f"R_RISCV_HI20\t{symbol}"),
                ins(load),
            ),
            section(
                "wifi_nvs_set",
                ins(f"li\ta5,{count}"),
                ins(jump),
                "0000001c <.L1>:",
                "00000020 <.L2>:",
                "\t...",
            ),
            extra,
            "ieee80211_output.o:     file format elf32-littleriscv",
            section("last", ins("not read")),
        ]
    )


@pytest.mark.parametrize(
    ("new", "changed"),
    [
        pytest.param({}, "", id="same"),
        pytest.param({"count": 90}, "", id="number"),
        pytest.param({"load": "lw\ta5,0(a4) # 90 <.L9>"}, "", id="comment"),
        pytest.param({"symbol": ".L8"}, "", id="label"),
        pytest.param({"jump": "beq\ta0,a1,2c <.L1>"}, "", id="moved-target"),
        pytest.param({"jump": "beq\ta0,a1,1c <.L2>"}, "+<.L#1>:", id="other-target"),
        pytest.param(
            {"jump": "call8\t1c <write>"}, "+call8\t<write>", id="named-target"
        ),
        pytest.param({"load": "lw\ta5,44(a4)"}, "+lw\ta5,44(a4)", id="offset"),
        pytest.param({"load": ".word\t0x7"}, "+.word\t0x7", id="unknown-code"),
        pytest.param({"init": "li\ta1,88\n" + ins("li\ta1,89")}, "", id="setting"),
        pytest.param({"init": "sw\ta1,0(a2)"}, "+sw\ta1,N(a2)", id="init"),
        pytest.param({"load": "sw\ta5,0(a4)"}, "+sw\ta5,0(a4)", id="store"),
        pytest.param({"load": "lw\ta5,0(a3)"}, "+lw\ta5,0(a3)", id="register"),
        pytest.param(
            {"symbol": ".LANCHOR2"}, "+R_RISCV_HI20\t.LANCHOR2", id="variable"
        ),
        pytest.param({"symbol": "table+0x4"}, "+R_RISCV_HI20\ttable+0x4", id="address"),
        pytest.param(
            {"extra": section("wifi_nvs_new", ins("ret"))}, "+ret", id="function"
        ),
        pytest.param({"extra": "something new"}, "+something new", id="unknown-line"),
    ],
)
def test_compare(new: dict[str, int | str], changed: str) -> None:
    """Only places, the numbering of local labels and numbers that are only loaded may differ."""
    old = dump(symbol=".L7") if new.get("symbol") == ".L8" else dump()
    changes = check.compare(check.read_code(old), check.read_code(dump(**new)))
    assert (changed in changes) if changed else not changes


def test_table_set_up_by_another_file() -> None:
    """That would write to the flash after the driver was pointed at it."""
    call = section("last", reloc("R_RISCV_CALL_PLT\twifi_nvs_cfg_item_init"))
    with pytest.raises(ValueError, match="another file"):
        check.read_code(dump() + call)


CHIPS = ("esp32", "esp32c3")
UNTOUCHED = "CHECKED_LIBRARIES = {\n}\n"


def library_hashes(root: Path, version: str) -> dict[str, str]:
    return {
        c.upper(): check.library_hash(check.library_path(root / version, c))
        for c in CHIPS
    }


@pytest.fixture
def output(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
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
        lambda version: (tmp_path / version, None),
    )
    monkeypatch.setattr(check, "find_objdump", lambda idf, target: "objdump")
    monkeypatch.setattr(
        check, "run_objdump", lambda tool, library, *args: library.read_text("utf-8")
    )
    monkeypatch.setattr(check, "make_source", lambda dump, softap: "")
    return file


def replace_library(output: Path, version: str, text: str) -> None:
    path = check.library_path(output.parent / version, "esp32c3")
    path.write_text(text, encoding="utf-8")


def listed(output: Path) -> dict[str, dict[str, str]]:
    names = {}
    exec(output.read_text(encoding="utf-8"), names)  # noqa: S102
    return names["CHECKED_LIBRARIES"]


def test_version_with_other_numbers_is_added(output: Path) -> None:
    """The new version is listed with its own hashes, next to the older one."""
    replace_library(output, NEW, dump(count=90))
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
    assert (
        "ESP32:\n    only the number of settings changed\nESP32C3:\n    --- "
        in capsys.readouterr().out
    )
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
    assert "ESP32, ESP32C3:\n    only the number" in capsys.readouterr().out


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
        pytest.param(OLD, dump(count=90), "is not the library", id="other-old-library"),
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
        check.read_code("")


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


def test_file_is_what_the_script_writes() -> None:
    """The list in the repository was not edited by hand."""
    assert check.LIBRARIES_FILE.read_text(encoding="utf-8") == check.render(
        check.CHECKED_LIBRARIES
    )
