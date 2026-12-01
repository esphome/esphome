"""Tests for reporting flash that no symbol covers."""

from unittest.mock import patch

from esphome.analyze_memory import MemorySection
from esphome.analyze_memory.cli import MemoryAnalyzerCLI

from . import completed, make_analyzer


def _analyzer(second: str) -> MemoryAnalyzerCLI:
    """Uncovered bytes: 100 in .text, 300 in ``second`` (.data when .rodata is RAM)."""
    analyzer = make_analyzer(cls=MemoryAnalyzerCLI)
    analyzer.rodata_in_ram = second == ".data"
    analyzer.sections[".text"] = MemorySection(
        ".text", total_size=1000, symbol_size=900
    )
    analyzer.sections[second] = MemorySection(second, total_size=500, symbol_size=200)
    return analyzer


def test_unattributed_flash_counts_text_and_rodata() -> None:
    analyzer = _analyzer(".rodata")
    assert analyzer.get_unattributed_flash() == (100, 300)
    assert (
        "Unattributed flash: 400 B (.text: 100 B | .rodata: 300 B)"
        in analyzer.generate_report()
    )


def test_unattributed_flash_leaves_out_rodata_in_ram() -> None:
    """ESP8266 counts .rodata as .data (RAM), so its gap is in the RAM line."""
    analyzer = _analyzer(".data")
    assert analyzer.get_unattributed_flash() == (100, 0)
    report = analyzer.generate_report()
    assert "Unattributed flash: 100 B (.text: 100 B)" in report
    assert "Unattributed RAM: 300 B" in report


def test_no_unattributed_flash_line_when_covered() -> None:
    analyzer = make_analyzer(cls=MemoryAnalyzerCLI)
    analyzer.sections[".text"] = MemorySection(".text", total_size=100, symbol_size=100)
    assert "Unattributed flash" not in analyzer.generate_report()


def test_long_section_names_are_counted() -> None:
    """Long names (LN882H) count; sections not loaded (Xtensa .xt.prop) do not."""
    readelf = (
        "  [ 3] .flash_copysection PROGBITS        00010000 001000 002bc8 00  AX  0   0  4\n"
        "  [ 9] .xt.prop._ZN7esphome4wifi4textEv PROGBITS 00000000 0a0000 000030 00"
        "      0   0  1\n"
    )
    analyzer = make_analyzer()
    with patch(
        "esphome.analyze_memory.subprocess.run", return_value=completed(readelf)
    ) as run:
        analyzer._parse_sections()
    assert "-SW" in run.call_args.args[0]
    assert analyzer.sections[".text"].total_size == 0x2BC8
