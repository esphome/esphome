"""Tests for script/check_esp32_wifi_libraries.py."""

from collections.abc import Callable
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "script"))

import check_esp32_wifi_libraries as check  # noqa: E402

import esphome.config_validation as cv  # noqa: E402

OLD = cv.Version(6, 1, 1)
NEW = cv.Version(6, 1, 2)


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
    load: str = "lw\ta5,0(a4)",
    symbol: str = "wifi_nvs_get",
    extra: str = "",
) -> str:
    """Return what objdump prints for a library with the settings code between two other files."""
    return "\n".join(
        [
            "In archive libnet80211.a:",
            "",
            "ieee80211.o:     file format elf32-littleriscv",
            section("other", ins("not read")),
            "ieee80211_nvs.o:     file format elf32-littleriscv",
            section("wifi_nvs_cfg_init", ins(f"li\ta1,{count}")),
            section(
                "wifi_nvs_init", ins("jal\t0 <x>"), reloc(f"R_RISCV_JAL\t{symbol}")
            ),
            section("wifi_nvs_deinit", ins("ret"), "\t..."),
            section("wifi_nvs_load", ins(load), ins(f"li\ta5,{count}")),
            section("wifi_nvs_set", ins(f"beq\ta0,a1,{count} <.L{count}>"), extra),
            "ieee80211_output.o:     file format elf32-littleriscv",
            section("last", ins("not read")),
        ]
    )


@pytest.mark.parametrize(
    ("new", "changed"),
    [
        pytest.param({}, "", id="same"),
        pytest.param({"count": 90}, "", id="number"),
        pytest.param({"load": "lw\ta5,44(a4)"}, "", id="offset"),
        pytest.param({"load": "sw\ta5,0(a4)"}, "+sw a5,N(aN)", id="store"),
        pytest.param({"load": "lw\ta5,0(a3)"}, "+lw a5,0(a3)", id="register"),
        pytest.param({"symbol": "memcpy"}, "+R_RISCV_JAL memcpy", id="symbol"),
        pytest.param({"symbol": ".bss.a+0x4"}, "+R_RISCV_JAL .bss.a+0x4", id="address"),
        pytest.param(
            {"extra": section("wifi_nvs_new", ins("ret"))}, "+ret", id="function"
        ),
    ],
)
def test_compare(new: dict[str, int | str], changed: str) -> None:
    """Only a number of an instruction may differ."""
    changes = check.compare(check.read_code(dump()), check.read_code(dump(**new)))
    assert bool(changes) is bool(changed)
    if changed.startswith("+R_") or changed == "+ret":
        assert changed in changes


@pytest.mark.parametrize(
    "text",
    [
        pytest.param("", id="empty"),
        pytest.param(dump().replace("ieee80211_nvs.o", "other.o"), id="no-object"),
        pytest.param(dump().replace("wifi_nvs_load", "renamed"), id="no-function"),
        pytest.param(dump(extra="something new"), id="unknown-line"),
    ],
)
def test_unreadable_library(text: str) -> None:
    """Code that is not read as expected is an error, not an equal library."""
    with pytest.raises(ValueError):
        check.read_code(text)


CHIPS = ("esp32", "esp32c3")
UNTOUCHED = "untouched"


@pytest.fixture
def output(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """Set up two ESP-IDF versions with the same libraries, the older one listed."""
    for version in (OLD, NEW):
        for chip in CHIPS:
            path = check.library_path(tmp_path / str(version), chip)
            path.parent.mkdir(parents=True)
            path.write_text(dump(), encoding="utf-8")
    hashes = {c.upper(): check.library_hash(tmp_path / str(OLD), c) for c in CHIPS}
    file = tmp_path / "checked_libraries.py"
    file.write_text(UNTOUCHED, encoding="utf-8")
    monkeypatch.setattr(check, "CHECKED_LIBRARIES", {OLD: hashes})
    monkeypatch.setattr(check, "LIBRARIES_FILE", file)
    monkeypatch.setattr(check, "VARIANTS", ["ESP32", "ESP32C3", "ESP32H2"])
    monkeypatch.setattr(
        check, "check_esp_idf_install", lambda version: (tmp_path / version, None)
    )
    monkeypatch.setattr(
        check,
        "objdump_for",
        lambda framework, chip: (
            lambda *args: check.library_path(framework, chip).read_text("utf-8")
        ),
    )
    monkeypatch.setattr(check, "make_source", lambda dump, softap: "")
    return file


def replace_library(output: Path, version: cv.Version, text: str) -> None:
    path = check.library_path(output.parent / str(version), "esp32c3")
    path.write_text(text, encoding="utf-8")


def listed(output: Path) -> dict[cv.Version, dict[str, str]]:
    names = {}
    exec(output.read_text(encoding="utf-8"), names)  # noqa: S102
    return names["CHECKED_LIBRARIES"]


def test_version_with_other_numbers_is_added(output: Path) -> None:
    """The new version is listed with its own hashes, next to the older one."""
    replace_library(output, NEW, dump(count=90))
    assert check.check_version(NEW, reviewed=False)
    new = {c.upper(): check.library_hash(output.parent / str(NEW), c) for c in CHIPS}
    assert listed(output) == {**check.CHECKED_LIBRARIES, NEW: new}


def test_changed_code_needs_a_review(
    output: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """One changed chip keeps the whole version out until a person has looked at it."""
    replace_library(output, NEW, dump(load="sw\ta5,0(a4)"))
    assert not check.check_version(NEW, reviewed=False)
    assert output.read_text(encoding="utf-8") == UNTOUCHED
    assert "ESP32: only numbers changed\nESP32C3: CHANGED" in capsys.readouterr().out
    assert check.check_version(NEW, reviewed=True)
    assert set(listed(output)) == {OLD, NEW}


def test_new_chip_needs_a_review(output: Path) -> None:
    """There is nothing to compare a new chip with."""
    del check.CHECKED_LIBRARIES[OLD]["ESP32C3"]
    assert not check.check_version(NEW, reviewed=False)
    assert output.read_text(encoding="utf-8") == UNTOUCHED
    assert check.check_version(NEW, reviewed=True)


@pytest.mark.parametrize("version", [OLD, NEW])
def test_unreadable_library_is_never_added(output: Path, version: cv.Version) -> None:
    """--reviewed does not cover a library that was not read, or an older one that is not the listed one."""
    replace_library(output, version, "")
    with pytest.raises(ValueError):
        check.check_version(NEW, reviewed=True)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


def test_table_that_cannot_be_made_is_never_added(
    output: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The build makes the table from the same library."""

    def fail(dump: Callable[..., str], softap: bool) -> str:
        raise KeyError("a7")

    monkeypatch.setattr(check, "make_source", fail)
    with pytest.raises(KeyError):
        check.check_version(NEW, reviewed=True)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


def test_listed_version_is_left_alone(output: Path) -> None:
    assert check.check_version(OLD, reviewed=False)
    assert output.read_text(encoding="utf-8") == UNTOUCHED


def test_file_is_what_the_script_writes() -> None:
    """The list in the repository was not edited by hand."""
    assert check.LIBRARIES_FILE.read_text(encoding="utf-8") == check.render(
        check.CHECKED_LIBRARIES
    )


def test_render_beta() -> None:
    assert 'cv.Version(6, 2, 0, "beta1"): {' in check.render(
        {cv.Version(6, 2, 0, "beta1"): {}}
    )
