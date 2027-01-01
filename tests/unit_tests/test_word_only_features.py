"""Tests for the word-only IRAM features decided after the ESP-IDF link."""

from __future__ import annotations

from collections.abc import Callable
import logging
from pathlib import Path
import struct

import pytest

from esphome import word_only_features
from esphome.components.esp32 import RawSdkconfigValue
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE, EsphomeError
from esphome.espidf import elf32
from esphome.writer import ESPHOME_H_EXCLUDE

FIRST = "USE_TEST_WORD_ONLY"
SECOND = "USE_SECOND_WORD_ONLY"
SRAM0_END = 0x400A0000
MARGIN = word_only_features.SPARE_MARGIN


def _elf(symbols: dict[str, int], undefined: frozenset[str] = frozenset()) -> bytes:
    """A minimal ELF32 little-endian file with a symbol table; ``undefined`` names are references (SHN_UNDEF)."""
    strtab = b"\0"
    syms = struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
    for name, value in symbols.items():
        shndx = 0 if name in undefined else 0xFFF1
        syms += struct.pack("<IIIBBH", len(strtab), value, 0, 0, 0, shndx)
        strtab += name.encode() + b"\0"
    header_size = 52
    syms_off = header_size
    str_off = syms_off + len(syms)
    sh_off = str_off + len(strtab)
    header = b"\x7fELF" + bytes([1, 1, 1]) + bytes(9)
    header += struct.pack(
        "<HHIIIIIHHHHHH", 2, 94, 1, 0, 0, sh_off, 0, header_size, 0, 0, 40, 3, 0
    )
    sections = struct.pack("<10I", *([0] * 10))
    sections += struct.pack("<10I", 0, 2, 0, 0, syms_off, len(syms), 2, 1, 4, 16)
    sections += struct.pack("<10I", 0, 3, 0, 0, str_off, len(strtab), 0, 0, 1, 0)
    return header + syms + strtab + sections


@pytest.fixture
def build(setup_core: Path) -> Path:
    CORE.name = "test"
    CORE.build_path = setup_core / "build"
    CORE.relative_src_path("esphome", "core").mkdir(parents=True)
    return setup_core


def _write_elf(tmp_path: Path, spare: int | None) -> Path:
    symbols = {"_sram1_iram_start": SRAM0_END}
    if spare is not None:
        symbols["_iram_end"] = SRAM0_END - spare
    elf = tmp_path / "test.elf"
    elf.write_bytes(_elf(symbols))
    return elf


def _header_path() -> Path:
    return CORE.relative_src_path(*word_only_features.HEADER_TARGET.split("/"))


def _write_header() -> str:
    """What the writer does before every build."""
    path = _header_path()
    word_only_features.write_header(path)
    return path.read_text()


FINE_SPARE = 32 * 1024  # Enough IRAM for TLSF's finer size classes


@pytest.mark.parametrize(
    ("count", "size", "option_bytes", "spare", "expected"),
    [
        (87, 84, 0, FINE_SPARE, 87 * 88),
        (1, 13, 0, FINE_SPARE, 16 + 4),
        # The smallest payload TLSF hands out
        (1024, 4, 0, FINE_SPARE, 1024 * (12 + 4)),
        # The canaries are part of the request TLSF raises to its 12 B minimum
        (1, 4, 12, FINE_SPARE, 20),
        (1, 84, 12, FINE_SPARE, 100),
        # Task tracking alone, and with poisoning
        (87, 84, 4, FINE_SPARE, 87 * 92),
        (1, 84, 16, FINE_SPARE, 104),
        # Measured on a board: the block keeps the size class it was rounded up to
        (1, 32772, 0, 40000, 34820),
        (1, 32768, 0, 40000, 32772),
        # A smaller heap has coarser classes, still used just above 16 KB as the heap is smaller than the spare IRAM
        (1, 84, 0, 16 * 1024, 88 + 4),
        (1, 4100, 0, 18 * 1024, 4608 + 4),
        (1, 4100, 0, 18 * 1024 + 4, 4352 + 4),
    ],
)
def test_heap_bytes(
    count: int, size: int, option_bytes: int, spare: int, expected: int
) -> None:
    """Rounded to TLSF's size classes, plus the block header and what the heap debug options add."""
    assert word_only_features.heap_bytes(count, size, option_bytes, spare) == expected


@pytest.mark.parametrize(
    ("option", "nbytes"),
    [
        ("CONFIG_HEAP_POISONING_LIGHT", 12),
        ("CONFIG_HEAP_POISONING_COMPREHENSIVE", 12),
        ("CONFIG_HEAP_TASK_TRACKING", 4),
    ],
)
@pytest.mark.parametrize(
    ("value", "enabled"),
    [
        (True, True),
        (RawSdkconfigValue("y"), True),
        (RawSdkconfigValue("n"), False),
        (False, False),
    ],
)
def test_heap_options_follow_the_yaml(
    option: str, nbytes: int, value: bool | RawSdkconfigValue, enabled: bool
) -> None:
    CORE.data[KEY_ESP32] = {KEY_SDKCONFIG_OPTIONS: {option: value}}
    assert word_only_features.heap_option_bytes() == nbytes * enabled


def test_no_heap_options_without_esp32_data() -> None:
    assert word_only_features.heap_option_bytes() == 0


def test_empty_blocks_cost_nothing() -> None:
    """word_only_calloc(0) allocates nothing, so an empty reservation leaves the whole budget."""
    word_only_features.add_reserved(0, count=4)
    word_only_features.add_feature(FIRST, 0)
    assert word_only_features.costs(FINE_SPARE) == ({FIRST: (0, 0)}, 0)
    assert word_only_features.decide(MARGIN)[0] == {FIRST: True}


@pytest.mark.parametrize(
    ("spare", "expected"),
    [
        (23116, 23116),
        (0, 0),
        # The code reaches past the end of SRAM0
        (-0x100, 0),
    ],
)
def test_spare_iram_reads_the_linked_symbols(
    tmp_path: Path, spare: int, expected: int
) -> None:
    assert word_only_features.spare_iram(_write_elf(tmp_path, spare)) == expected


def _patch(data: bytes, offset: int, fmt: str, *values: int) -> bytes:
    out = bytearray(data)
    struct.pack_into(fmt, out, offset, *values)
    return bytes(out)


def _symtab_header(data: bytes) -> int:
    """Offset of the symbol table's section header in a file from _elf()."""
    (shoff,) = struct.unpack_from("<I", data, 0x20)
    return shoff + 40


@pytest.mark.parametrize(
    ("damage", "message"),
    [
        pytest.param(lambda d: d[:40], "not a 32-bit", id="short_header"),
        pytest.param(lambda d: b"\x7fELF\x02\x01" + d[6:], "not a 32-bit", id="elf64"),
        pytest.param(
            lambda d: d[:-30],
            "truncated section header table",
            id="truncated_section_table",
        ),
        pytest.param(
            lambda d: d[:60],
            "truncated section header table",
            id="cut_after_the_header",
        ),
        pytest.param(
            lambda d: _patch(d, 0x2E, "<H", 20), "section header size", id="shentsize"
        ),
        pytest.param(
            # Extended numbering: the count would be in section 0
            lambda d: _patch(d, 0x30, "<H", 0),
            "no section header count",
            id="extended_section_count",
        ),
        pytest.param(
            # A table at offset 0 would read the ELF header as section headers
            lambda d: _patch(d, 0x20, "<I", 0),
            "invalid section header offset",
            id="section_table_over_the_header",
        ),
        pytest.param(
            lambda d: _patch(d, _symtab_header(d) + 36, "<I", 8),
            "invalid symbol table",
            id="symbol_entry_size",
        ),
        pytest.param(
            lambda d: _patch(d, _symtab_header(d) + 24, "<I", 9),
            "invalid symbol table",
            id="string_table_link",
        ),
        pytest.param(
            # The symbol table names itself as its string table
            lambda d: _patch(d, _symtab_header(d) + 24, "<I", 1),
            "invalid symbol table",
            id="string_table_link_to_the_symbols",
        ),
        pytest.param(
            # A section table far past the end of the file is refused before it is read
            lambda d: _patch(d, 0x30, "<H", 0xFFFF),
            "truncated section header table",
            id="section_count",
        ),
        pytest.param(
            lambda d: _patch(d, _symtab_header(d) + 20, "<I", 16 * 3 + 8),
            "invalid symbol table",
            id="partial_symbol_entry",
        ),
        pytest.param(
            lambda d: _patch(d, _symtab_header(d) + 20, "<I", 0x10000),
            "truncated symbol table",
            id="symbol_table_size",
        ),
        pytest.param(
            # The string table ends before the last name's terminator
            lambda d: _patch(d, _symtab_header(d) + 40 + 20, "<I", 5),
            "truncated string table",
            id="string_table_size",
        ),
        pytest.param(
            lambda d: _patch(d, _symtab_header(d) + 40 + 20, "<I", 0x10000),
            "truncated string table",
            id="string_table_past_the_file",
        ),
    ],
)
def test_elf_reader_rejects_bad_tables(
    tmp_path: Path, damage: Callable[[bytes], bytes], message: str
) -> None:
    elf = tmp_path / "test.elf"
    elf.write_bytes(damage(_elf({"_iram_end": 1, "_sram1_iram_start": 2})))
    with pytest.raises(ValueError, match=message):
        elf32.symbol_values(elf, ["_sram1_iram_start"])


def test_spare_iram_needs_both_symbols(tmp_path: Path) -> None:
    with pytest.raises(EsphomeError, match="_iram_end"):
        word_only_features.spare_iram(_write_elf(tmp_path, None))


def test_header_without_features_defines_nothing(build: Path) -> None:
    assert "#define" not in _write_header()


def test_new_feature_starts_on_and_keeps_the_last_decision(build: Path) -> None:
    word_only_features.add_feature(FIRST, 1024)
    assert f"#define {FIRST}" in _write_header()
    # An unchanged decision leaves the header alone
    assert not word_only_features.write_header(_header_path())
    _header_path().write_text(f"// {FIRST}: off\n")
    assert f"#define {FIRST}" not in _write_header()


def test_testing_mode_compiles_the_feature(build: Path) -> None:
    word_only_features.add_feature(FIRST, 1024)
    _header_path().write_text(f"// {FIRST}: off\n")
    CORE.testing_mode = True
    assert f"#define {FIRST}" in _write_header()
    assert not word_only_features.check_after_link(_write_elf(build, 0))


def test_feature_turns_off_and_back_on_from_the_link(build: Path) -> None:
    word_only_features.add_feature(FIRST, 84, count=87)
    word_only_features.add_reserved(352, count=2)
    _write_header()
    # 88 B blocks: this little IRAM is a heap with coarse size classes
    need = 87 * 92 + 712 + MARGIN
    # Fits: the build stands
    assert not word_only_features.check_after_link(_write_elf(build, need))
    # One byte short: off, and the build runs again
    assert word_only_features.check_after_link(_write_elf(build, need - 1))
    assert f"// {FIRST}: off" in _header_path().read_text()
    # Same answer next time: no second rebuild
    _write_header()
    assert not word_only_features.check_after_link(_write_elf(build, need - 1))
    assert word_only_features.check_after_link(_write_elf(build, need))
    assert f"#define {FIRST}" in _header_path().read_text()


def test_unreadable_elf_turns_every_feature_off(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    word_only_features.add_feature(FIRST, 96)
    word_only_features.add_feature(SECOND, 96)
    _write_header()
    elf = build / "test.elf"
    elf.write_bytes(b"not an elf")
    with caplog.at_level(logging.INFO):
        assert word_only_features.check_after_link(elf)
    assert "#define" not in _header_path().read_text()
    assert any(
        "all off, could not read the free IRAM from" in r.getMessage()
        for r in caplog.records
    )


def test_calls_for_one_define_add_up() -> None:
    word_only_features.add_feature(FIRST, 96)
    word_only_features.add_feature(FIRST, 192)
    assert word_only_features.decide(MARGIN + 295)[0] == {FIRST: False}
    assert word_only_features.decide(MARGIN + 296)[0] == {FIRST: True}


@pytest.mark.parametrize(
    ("spare", "expected", "summary"),
    [
        # 10 blocks of 100 B (108 B each: rounded up to 104 B, and the header), of which 4 must fit
        (1080, {FIRST: True, SECOND: False}, f"{FIRST} on (1080 B)"),
        (1079, {FIRST: True, SECOND: False}, f"{FIRST} on (1079 of 1080 B)"),
        (432, {FIRST: True, SECOND: False}, f"{FIRST} on (432 of 1080 B)"),
        # Too little for the minimum: the next feature gets the room
        (431, {FIRST: False, SECOND: True}, f"{FIRST} off (needs 432 B, 431 B left)"),
        (1096, {FIRST: True, SECOND: True}, f"{FIRST} on (1080 B)"),
    ],
)
def test_a_feature_with_a_minimum_takes_what_is_left(
    spare: int, expected: dict[str, bool], summary: str
) -> None:
    word_only_features.add_feature(FIRST, 100, count=10, min_count=4)
    word_only_features.add_feature(SECOND, 8)
    decisions, line = word_only_features.decide(MARGIN + spare)
    assert decisions == expected
    assert summary in line


def test_a_minimum_above_the_count_asks_for_every_block() -> None:
    word_only_features.add_feature(FIRST, 100, count=2, min_count=4)
    assert word_only_features.decide(MARGIN + 215)[0] == {FIRST: False}
    assert word_only_features.decide(MARGIN + 216)[0] == {FIRST: True}


@pytest.mark.parametrize(
    ("spare", "expected"),
    [
        # Both fit
        (MARGIN + 3080, {FIRST: True, SECOND: True}),
        # Only the first request fits: it wins even though the second is smaller
        (MARGIN + 2052, {FIRST: True, SECOND: False}),
        # The first does not fit; the second still does
        (MARGIN + 1500, {FIRST: False, SECOND: True}),
        (MARGIN + 1027, {FIRST: False, SECOND: False}),
    ],
)
def test_features_are_taken_in_request_order(
    spare: int, expected: dict[str, bool]
) -> None:
    word_only_features.add_feature(FIRST, 2048)
    word_only_features.add_feature(SECOND, 1024)
    assert word_only_features.decide(spare)[0] == expected


def test_log_line_gives_each_decision_and_why(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    word_only_features.add_reserved(512)
    word_only_features.add_feature(FIRST, 2048)
    word_only_features.add_feature(SECOND, 1024)
    _write_header()
    with caplog.at_level(logging.INFO):
        word_only_features.check_after_link(_write_elf(build, MARGIN + 516 + 2552))
    lines = [r.getMessage() for r in caplog.records if r.levelno == logging.INFO]
    expected = (
        f"Word-only IRAM: {MARGIN + 3068} B free after code, 516 B reserved, {MARGIN} B margin; "
        f"{FIRST} on (2052 B), {SECOND} off (needs 1028 B, 500 B left)"
    )
    assert lines == [expected]


def test_missing_linker_symbols_fail_the_build(build: Path) -> None:
    """A readable ELF without the symbols means the linker script changed: an error, not every feature off."""
    word_only_features.add_feature(FIRST, 96)
    _write_header()
    with pytest.raises(EsphomeError, match="linker script"):
        word_only_features.check_after_link(_write_elf(build, None))


def test_symbol_defined_twice_is_refused(tmp_path: Path) -> None:
    elf = tmp_path / "test.elf"
    # A second _iram_end with another value: rename "_iram_enX" after building
    data = _elf({"_iram_end": 1, "_sram1_iram_start": 2, "_iram_enX": 3})
    elf.write_bytes(data.replace(b"_iram_enX", b"_iram_end"))
    with pytest.raises(EsphomeError, match="twice"):
        elf32.symbol_values(elf, ["_iram_end"])
    # The same value twice is fine
    data = _elf({"_iram_end": 1, "_iram_enX": 1})
    elf.write_bytes(data.replace(b"_iram_enX", b"_iram_end"))
    assert elf32.symbol_values(elf, ["_iram_end"]) == {"_iram_end": 1}


def test_symbol_defined_twice_fails_the_build(build: Path) -> None:
    """Two values for a linker symbol mean the link went wrong: an error, not every feature off."""
    word_only_features.add_feature(FIRST, 96)
    _write_header()
    elf = build / "test.elf"
    data = _elf({"_iram_end": 1, "_sram1_iram_start": SRAM0_END, "_iram_enX": 3})
    elf.write_bytes(data.replace(b"_iram_enX", b"_iram_end"))
    with pytest.raises(EsphomeError, match="twice"):
        word_only_features.check_after_link(elf)


def test_requested_follows_the_features() -> None:
    assert not word_only_features.requested()
    word_only_features.add_feature(FIRST, 96)
    assert word_only_features.requested()


def test_unreadable_header_warns_and_starts_over(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    word_only_features.add_feature(FIRST, 96)
    _header_path().write_bytes(b"// USE_TEST_WORD_ONLY: off\n\xff")
    with caplog.at_level(logging.WARNING):
        assert word_only_features.write_header(_header_path())
    assert f"#define {FIRST}" in _header_path().read_text()
    assert any("Could not read" in r.message for r in caplog.records)


def test_undefined_symbol_is_not_a_definition(tmp_path: Path) -> None:
    """An undefined _iram_end (value 0) would claim a gigabyte free; it counts as missing."""
    elf = tmp_path / "test.elf"
    elf.write_bytes(
        _elf(
            {"_sram1_iram_start": SRAM0_END, "_iram_end": 0},
            undefined=frozenset({"_iram_end"}),
        )
    )
    assert elf32.symbol_values(elf, ["_iram_end", "_sram1_iram_start"]) == {
        "_sram1_iram_start": SRAM0_END
    }
    with pytest.raises(EsphomeError, match="_iram_end"):
        word_only_features.spare_iram(elf)


@pytest.mark.parametrize(
    ("resolved", "nbytes"),
    [
        ("#define CONFIG_HEAP_POISONING_LIGHT 1\n", 12),
        ("#define CONFIG_HEAP_POISONING_COMPREHENSIVE 1\n", 12),
        ("#define CONFIG_HEAP_POISONING_DISABLED 1\n", 0),
        # Spacing the generator could change
        ("#define  CONFIG_HEAP_POISONING_LIGHT\t1\n", 12),
        # Another option whose name starts with the same text
        ("#define CONFIG_HEAP_POISONING_LIGHT_X 1\n", 0),
        ("#define CONFIG_HEAP_TASK_TRACKING 1\n", 4),
        (
            "#define CONFIG_HEAP_POISONING_LIGHT 1\n#define CONFIG_HEAP_TASK_TRACKING 1\n",
            16,
        ),
    ],
)
def test_heap_options_follow_the_resolved_sdkconfig(
    build: Path, resolved: str, nbytes: int
) -> None:
    """Menuconfig can turn the options on or off whatever the YAML asked for."""
    CORE.data[KEY_ESP32] = {
        KEY_SDKCONFIG_OPTIONS: {"CONFIG_HEAP_POISONING_LIGHT": not nbytes}
    }
    sdkconfig_h = CORE.relative_build_path("build", "config", "sdkconfig.h")
    sdkconfig_h.parent.mkdir(parents=True)
    sdkconfig_h.write_text(resolved)
    assert word_only_features.heap_option_bytes() == nbytes


def _sdkconfig_directory(path: Path) -> None:
    # A directory where the file should be: reading it fails with an OSError other than "not found"
    path.mkdir(parents=True)


def _sdkconfig_bad_utf8(path: Path) -> None:
    path.parent.mkdir(parents=True)
    path.write_bytes(b"#define CONFIG_X 1\n\xff\n")


@pytest.mark.parametrize(
    "damage",
    [
        pytest.param(_sdkconfig_directory, id="directory"),
        pytest.param(_sdkconfig_bad_utf8, id="invalid_utf8"),
    ],
)
def test_unreadable_sdkconfig_turns_every_feature_off(
    build: Path,
    caplog: pytest.LogCaptureFixture,
    damage: Callable[[Path], None],
) -> None:
    word_only_features.add_feature(FIRST, 96)
    _write_header()
    damage(CORE.relative_build_path("build", "config", "sdkconfig.h"))
    with caplog.at_level(logging.WARNING):
        assert word_only_features.check_after_link(_write_elf(build, MARGIN + 1000))
    assert "#define" not in _header_path().read_text()
    assert any(
        "all off, could not read the resolved sdkconfig" in r.getMessage()
        for r in caplog.records
    )


def test_missing_sdkconfig_warns_once_and_uses_the_yaml(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    CORE.data[KEY_ESP32] = {
        KEY_SDKCONFIG_OPTIONS: {"CONFIG_HEAP_POISONING_LIGHT": True}
    }
    word_only_features.add_reserved(84)
    word_only_features.add_feature(FIRST, 84)
    word_only_features.add_feature(SECOND, 84)
    with caplog.at_level(logging.WARNING):
        assert word_only_features.costs(FINE_SPARE) == (
            {FIRST: (100, 100), SECOND: (100, 100)},
            100,
        )
    warnings = [
        r
        for r in caplog.records
        if "sdkconfig.h not found, heap options taken from the YAML" in r.getMessage()
    ]
    assert len(warnings) == 1


def test_truncated_define_line_is_skipped(build: Path) -> None:
    """A header cut after "#define " is regenerated, not a crash."""
    word_only_features.add_feature(FIRST, 96)
    _header_path().write_text("#pragma once\n#define \n")
    assert f"#define {FIRST}" in _write_header()


def test_excluded_define_stays_off(build: Path) -> None:
    word_only_features.add_feature(FIRST, 96)
    word_only_features.exclude(FIRST)
    assert f"// {FIRST}: off" in _write_header()
    decisions, summary = word_only_features.decide(MARGIN + 10000)
    assert decisions == {FIRST: False}
    assert f"{FIRST} off (a request opted out with PSRAM)" in summary


def _rebuild_warnings(caplog: pytest.LogCaptureFixture) -> list[str]:
    return [
        r.getMessage()
        for r in caplog.records
        if r.getMessage().startswith(
            (
                "Word-only IRAM: the rebuild changed",
                "Word-only IRAM: could not check the rebuilt",
            )
        )
    ]


def _link_turning_on(build: Path, spare: int) -> None:
    """A link that turns FIRST and SECOND on, as the build before the rebuild does."""
    CORE.relative_build_path("build", "config").mkdir(parents=True)
    CORE.relative_build_path("build", "config", "sdkconfig.h").write_text("")
    word_only_features.add_feature(FIRST, 1024)
    word_only_features.add_feature(SECOND, 1024)
    _header_path().write_text(f"// {FIRST}: off\n// {SECOND}: off\n")
    assert word_only_features.check_after_link(_write_elf(build, spare))


@pytest.mark.parametrize(
    ("rebuilt_spare", "expected"),
    [
        pytest.param(MARGIN + 2056, [], id="still_fits"),
        # The rebuild took IRAM: SECOND no longer fits
        pytest.param(
            MARGIN + 1028,
            [f"the next build turns them off: {SECOND}."],
            id="moved",
        ),
    ],
)
def test_rebuild_warns_with_the_features_that_no_longer_fit(
    build: Path,
    caplog: pytest.LogCaptureFixture,
    rebuilt_spare: int,
    expected: list[str],
) -> None:
    _link_turning_on(build, MARGIN + 2056)
    with caplog.at_level(logging.WARNING):
        word_only_features.check_after_rebuild(_write_elf(build, rebuilt_spare))
    warnings = _rebuild_warnings(caplog)
    # One warning per expected text, each holding it (strict: a missing or extra warning fails)
    assert all(
        text in warning for text, warning in zip(expected, warnings, strict=True)
    )


def test_unreadable_rebuilt_elf_warns(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    _link_turning_on(build, MARGIN + 2056)
    elf = build / "test.elf"
    elf.write_bytes(b"not an elf")
    with caplog.at_level(logging.WARNING):
        word_only_features.check_after_rebuild(elf)
    (warning,) = _rebuild_warnings(caplog)
    assert (
        "could not check the rebuilt firmware, could not read the free IRAM" in warning
    )


def test_rebuild_with_every_feature_off_reads_nothing(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """Nothing turned on, nothing to check: the ELF is not read (a bad one would warn)."""
    word_only_features.add_feature(FIRST, 1024)
    _write_header()
    assert word_only_features.check_after_link(_write_elf(build, 0))
    elf = build / "test.elf"
    elf.write_bytes(b"not an elf")
    with caplog.at_level(logging.WARNING):
        word_only_features.check_after_rebuild(elf)
    assert _rebuild_warnings(caplog) == []


def test_esphome_h_leaves_out_the_header() -> None:
    """main.cpp includes esphome.h, so a changed decision would always rebuild it."""
    assert Path(word_only_features.HEADER_TARGET) in ESPHOME_H_EXCLUDE
