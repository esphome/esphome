"""Tests for filing symbols by the archive the linker map places them in."""

import pytest

from esphome.analyze_memory import MemorySection, _archive_name

from . import make_analyzer
from .test_unnamed_ram import MAP_TEXT, SDK


@pytest.mark.parametrize(
    ("source", "expected"),
    [
        (f"{SDK}/libpp.a(wdev.o)", "pp"),
        ("esp-idf/esp_phy/libesp_phy.a(phy_init.c.obj)", "esp_phy"),
        ("libFrameworkArduino.a(core.cpp.o)", "FrameworkArduino"),
        ("obj/src/main.cpp.o", None),
        ("C:\\sdk\\libpp.a(wdev.o)", "pp"),
        ("/sdk (cached)/libphy.a(phy.o)", "phy"),
    ],
)
def test_archive_name(source: str, expected: str | None) -> None:
    assert _archive_name(source) == expected


def test_map_symbol_archives() -> None:
    """Each symbol gets the archive of the input section holding its address."""
    analyzer = make_analyzer()
    analyzer.__dict__["_map_text"] = MAP_TEXT
    analyzer._symbol_spans = [
        (0x40201010, 4, "wDev_ProcessFiq"),
        (0x3FFE8040, 0x40, "wDevCtrl"),
        (0x3FFE8028, 8, "main_only"),  # Object outside an archive
        (0x50000000, 4, "unplaced"),  # In no input section
    ]
    analyzer._map_symbol_archives()
    assert analyzer._symbol_archive_categories == {
        "wDev_ProcessFiq": "wifi_phy_pp",
        "wDevCtrl": "wifi_phy_pp",
    }


@pytest.mark.parametrize(
    ("symbol", "archive", "expected"),
    [
        # Names that patterns file elsewhere, from archives with one kind of code
        ("wDevCtrl", "pp", "wifi_phy_pp"),
        ("phy_reg_dump", "esp_eth", "ethernet_phy"),
        ("default_registered_chips", "spi_flash", "spi_flash"),
        ("process_segments", "bootloader_support", "bootloader"),
        ("sha256_prf_bits", "wpa_supplicant", "wifi_stack"),
    ],
)
def test_archive_category_beats_name_patterns(
    symbol: str, archive: str, expected: str
) -> None:
    analyzer = make_analyzer()
    assert analyzer._identify_component(symbol) != expected
    analyzer.__dict__["_map_text"] = (
        "Linker script and memory map\n\n.text 0x1000 0x10\n"
        f" .text 0x0000000000001000 0x10 /sdk/lib{archive}.a(x.o)\n"
    )
    analyzer._symbol_spans = [(0x1000, 4, symbol)]
    analyzer._map_symbol_archives()
    assert analyzer._identify_component(symbol) == expected


def test_archive_outside_the_table_keeps_name_patterns() -> None:
    analyzer = make_analyzer()
    expected = analyzer._identify_component("s_config")
    analyzer.__dict__["_map_text"] = (
        "Linker script and memory map\n\n.data 0x1000 0x10\n"
        " .data 0x0000000000001000 0x10 /sdk/libesp_hw_support.a(sleep_modes.c.obj)\n"
    )
    analyzer._symbol_spans = [(0x1000, 4, "s_config")]
    analyzer._map_symbol_archives()
    assert analyzer._symbol_archive_categories == {}
    assert analyzer._identify_component("s_config") == expected


def test_name_in_two_objects_gets_no_archive_category() -> None:
    """Static copies such as __func__$0 share a name, so the archive can't decide."""
    analyzer = make_analyzer()
    analyzer.__dict__["_map_text"] = (
        "Linker script and memory map\n\n.rodata 0x1000 0x20\n"
        " .rodata 0x0000000000001000 0x10 /sdk/libspi_flash.a(a.o)\n"
        " .rodata 0x0000000000001010 0x10 /sdk/libc.a(b.o)\n"
    )
    analyzer._symbol_spans = [
        (0x1000, 4, "__func__$0"),
        (0x1010, 4, "__func__$0"),
        (0x1004, 4, "spi_only"),
    ]
    analyzer._map_symbol_archives()
    assert analyzer._symbol_archive_categories == {"spi_only": "spi_flash"}


def _map(*lines: str) -> str:
    return "Linker script and memory map\n\n.data 0x1000 0x40\n" + "".join(
        f" {line}\n" for line in lines
    )


def test_overlapping_sections_of_two_objects_get_no_archive_category() -> None:
    analyzer = make_analyzer()
    analyzer.__dict__["_map_text"] = _map(
        ".data 0x0000000000001000 0x30 /sdk/libspi_flash.a(a.o)",
        ".data 0x0000000000001000 0x20 /sdk/libphy.a(b.o)",
    )
    analyzer._symbol_spans = [(0x1008, 4, "shared"), (0x1028, 4, "flash_tail")]
    analyzer._map_symbol_archives()
    assert analyzer._symbol_archive_categories == {"flash_tail": "spi_flash"}


def test_cswtch_tables_are_left_to_the_cswtch_pass() -> None:
    analyzer = make_analyzer()
    analyzer.__dict__["_map_text"] = _map(
        ".data 0x0000000000001000 0x20 /sdk/libpp.a(pp.o)"
    )
    analyzer._symbol_spans = [(0x1000, 8, "CSWTCH$12"), (0x1008, 4, "ppTask")]
    analyzer._map_symbol_archives()
    assert analyzer._symbol_archive_categories == {"ppTask": "wifi_phy_pp"}


def test_unnamed_ram_in_a_mapped_archive_ignores_symbol_weights() -> None:
    """A listed archive's unnamed RAM goes to its category, not its symbols' names."""
    analyzer = make_analyzer()
    analyzer.__dict__["_map_text"] = MAP_TEXT
    for section in (".data", ".bss"):
        analyzer.sections[section] = MemorySection(section)
    analyzer._symbol_spans = [(0x3FFE8040, 0x40, "wDevCtrl")]
    analyzer._symbol_components = {"wDevCtrl": "wifi_stack"}
    analyzer._attribute_unnamed_ram()
    assert (
        "libpp.a(wdev.o)",
        ".bss",
        "wifi_phy_pp",
        0x3000 - 0x40,
    ) in analyzer.get_unnamed_ram()
