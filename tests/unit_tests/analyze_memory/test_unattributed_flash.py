"""Tests for reporting flash that no symbol covers."""

from esphome.analyze_memory import MemorySection
from esphome.analyze_memory.cli import MemoryAnalyzerCLI

from . import make_analyzer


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
