"""Tests for the word-only IRAM gates decided after the ESP-IDF link."""

from __future__ import annotations

import logging
from pathlib import Path
import struct

import pytest

from esphome.core import CORE
from esphome.espidf import word_only_gates

GATE = "USE_TEST_WORD_ONLY"
SECOND = "USE_SECOND_WORD_ONLY"
SRAM0_END = 0x400A0000
MARGIN = word_only_gates.SPARE_MARGIN


def _elf(symbols: dict[str, int]) -> bytes:
    """A minimal ELF32 little-endian file with a symbol table."""
    strtab = b"\0"
    syms = struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
    for name, value in symbols.items():
        syms += struct.pack("<IIIBBH", len(strtab), value, 0, 0, 0, 0xFFF1)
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
    CORE.relative_src_path().mkdir(parents=True)
    return setup_core


def _write_elf(tmp_path: Path, spare: int | None) -> Path:
    symbols = {"_sram1_iram_start": SRAM0_END}
    if spare is not None:
        symbols["_iram_end"] = SRAM0_END - spare
    elf = tmp_path / "test.elf"
    elf.write_bytes(_elf(symbols))
    return elf


def _header() -> str:
    return CORE.relative_src_path(word_only_gates.HEADER_NAME).read_text()


def test_heap_bytes_rounds_to_words_and_adds_the_block_header() -> None:
    assert word_only_gates.heap_bytes(87, 84) == 87 * 88
    assert word_only_gates.heap_bytes(1, 5) == 8 + word_only_gates.HEAP_BLOCK_OVERHEAD


@pytest.mark.parametrize(("spare", "expected"), [(23116, 23116), (0, 0), (None, 0)])
def test_spare_iram_reads_the_linked_symbols(
    tmp_path: Path, spare: int | None, expected: int
) -> None:
    assert word_only_gates.spare_iram(_write_elf(tmp_path, spare)) == expected


def test_spare_iram_is_zero_when_the_code_reaches_sram1(tmp_path: Path) -> None:
    elf = tmp_path / "test.elf"
    elf.write_bytes(
        _elf({"_sram1_iram_start": SRAM0_END, "_iram_end": SRAM0_END + 0x100})
    )
    assert word_only_gates.spare_iram(elf) == 0


def test_prepare_without_requests_removes_the_header(build: Path) -> None:
    path = CORE.relative_src_path(word_only_gates.HEADER_NAME)
    path.write_text(f"#define {GATE}\n")
    word_only_gates.prepare()
    assert not path.exists()


def test_new_request_starts_on_and_keeps_the_last_decision(build: Path) -> None:
    word_only_gates.add_request(GATE, 1000)
    word_only_gates.prepare()
    assert f"#define {GATE}" in _header()
    CORE.relative_src_path(word_only_gates.HEADER_NAME).write_text(f"// {GATE}: off\n")
    word_only_gates.prepare()
    assert f"#define {GATE}" not in _header()


def test_testing_mode_compiles_the_gated_code(build: Path) -> None:
    word_only_gates.add_request(GATE, 1000)
    CORE.relative_src_path(word_only_gates.HEADER_NAME).write_text(f"// {GATE}: off\n")
    CORE.testing_mode = True
    word_only_gates.prepare()
    assert f"#define {GATE}" in _header()
    assert not word_only_gates.check_after_link(_write_elf(build, 0))


def test_gate_turns_off_and_back_on_from_the_link(build: Path) -> None:
    word_only_gates.add_request(GATE, 7656)
    word_only_gates.add_reserved(712)
    word_only_gates.prepare()
    need = 7656 + 712 + MARGIN
    # Fits: the build stands
    assert not word_only_gates.check_after_link(_write_elf(build, need))
    # One byte short: off, and the build runs again
    assert word_only_gates.check_after_link(_write_elf(build, need - 1))
    assert f"// {GATE}: off" in _header()
    # Same answer next time: no second rebuild
    word_only_gates.prepare()
    assert not word_only_gates.check_after_link(_write_elf(build, need - 1))
    assert word_only_gates.check_after_link(_write_elf(build, need))
    assert f"#define {GATE}" in _header()


def test_requests_add_up_for_one_define() -> None:
    word_only_gates.add_request(GATE, 100)
    word_only_gates.add_request(GATE, 200)
    decisions, _ = word_only_gates.decide(MARGIN + 299)
    assert decisions == {GATE: False}
    decisions, _ = word_only_gates.decide(MARGIN + 300)
    assert decisions == {GATE: True}


@pytest.mark.parametrize(
    ("spare", "expected"),
    [
        # Both fit
        (MARGIN + 3000, {GATE: True, SECOND: True}),
        # Only the first request fits: it wins even though the second is smaller
        (MARGIN + 2000, {GATE: True, SECOND: False}),
        # The first does not fit; the second still does
        (MARGIN + 1500, {GATE: False, SECOND: True}),
        (MARGIN + 999, {GATE: False, SECOND: False}),
    ],
)
def test_requests_are_taken_in_request_order(
    spare: int, expected: dict[str, bool]
) -> None:
    word_only_gates.add_request(GATE, 2000)
    word_only_gates.add_request(SECOND, 1000)
    decisions, _ = word_only_gates.decide(spare)
    assert decisions == expected


def test_log_line_gives_each_decision_and_why(
    build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    word_only_gates.add_reserved(500)
    word_only_gates.add_request(GATE, 2000)
    word_only_gates.add_request(SECOND, 1000)
    word_only_gates.prepare()
    with caplog.at_level(logging.INFO):
        word_only_gates.check_after_link(_write_elf(build, MARGIN + 500 + 2500))
    lines = [r.getMessage() for r in caplog.records if "Word-only IRAM" in r.message]
    expected = (
        f"Word-only IRAM: {MARGIN + 3000} B free after code, 500 B in buffers, {MARGIN} B margin; "
        f"{GATE} on (2000 B), {SECOND} off (needs 1000 B, 500 B left)"
    )
    assert lines == [expected]
