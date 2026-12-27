"""Tests for heuristic symbol pattern matching in the memory analyzer."""

import pytest

from esphome.analyze_memory import _split_patterns
from esphome.analyze_memory.const import CORE_SUBCATEGORY_PATTERNS

from . import make_analyzer


@pytest.mark.parametrize(
    "symbol",
    ["r_co_list_push_back", "r_rwip_reset", "rom_i2c_writeReg", "esp_rom_delay_us"],
)
def test_rom_symbols_are_rom_functions(symbol: str) -> None:
    assert make_analyzer()._identify_component(symbol) == "rom_functions"


@pytest.mark.parametrize(
    "symbol", ["r_ble_ll_conn_rx_data_pdu", "r_llc_hci_command_handler"]
)
def test_bluetooth_rom_symbols(symbol: str) -> None:
    assert make_analyzer()._identify_component(symbol) == "bluetooth_rom"


@pytest.mark.parametrize(
    "symbol",
    [
        "esphome__sensor_deltafilter_id__fn",
        "_esp_error_check_failed",
        "esp_set_time_from_rtc",
        "reserved_region_rom_data",
        "scanner_ble_gap_event",
        "timer_llc_poll",
    ],
)
def test_r_or_rom_inside_a_name_is_not_rom(symbol: str) -> None:
    assert make_analyzer()._identify_component(symbol) not in (
        "rom_functions",
        "bluetooth_rom",
    )


def test_split_patterns() -> None:
    assert _split_patterns({"a": ["^r_", "x", "^K$"], "b": ["y"]}) == (
        ("a", ("x",), ("r_",), frozenset({"K"})),
        ("b", ("y",), None, None),
    )


@pytest.mark.parametrize(
    ("symbol", "demangled", "expected"),
    [
        # "K" from "PKc" (const char *) used to make these wifi_config
        (
            "_ZN3nvs7Storage9writeItemEhNS_8ItemTypeEPKcPKvj",
            "nvs::Storage::writeItem(unsigned char, nvs::ItemType, char const*, void const*, unsigned int)",
            "nvs",
        ),
        ("K", "K", "crypto_hash"),
        ("GPIO_HOLD_MASK", "GPIO_HOLD_MASK", "gpio_driver"),
        # C patterns still apply to the demangled name when nothing else matches
        ("_Z5setupv", "setup()", "app_framework"),
        ("_ZSt9terminatev", "std::terminate()", "cpp_stdlib"),
        (
            "_ZSt11make_sharedISt6vectorIhSaIhEEJEESt10shared_ptrIT_EDpOT0_",
            "std::shared_ptr<std::vector<unsigned char> > std::make_shared<std::vector<unsigned char> >()",
            "cpp_stdlib",
        ),
        ("_ZN12_GLOBAL__N_13fooEv", "(anonymous namespace)::foo()", "cpp_anonymous"),
        # ESPHome's wrappers of libstdc++ throw helpers are C symbols
        (
            "__wrap__ZSt19__throw_logic_errorPKc",
            "__wrap__ZSt19__throw_logic_errorPKc",
            "cpp_runtime",
        ),
    ],
)
def test_mangled_names_skip_c_substrings(
    symbol: str, demangled: str, expected: str
) -> None:
    analyzer = make_analyzer()
    analyzer._demangle_cache = {symbol: demangled}
    assert analyzer._identify_component(symbol) == expected


def test_prefix_marker_only_in_split_tables() -> None:
    # "^" is only honoured in SYMBOL_PATTERNS and DEMANGLED_PATTERNS
    assert not any(
        p.startswith("^") for ps in CORE_SUBCATEGORY_PATTERNS.values() for p in ps
    )


@pytest.mark.parametrize("symbol", ["can_driver_install", "twai_start"])
def test_can_driver_symbols(symbol: str) -> None:
    assert make_analyzer()._identify_component(symbol) == "can_driver"


@pytest.mark.parametrize("symbol", ["scan_get_type", "scan_cancel"])
def test_can_inside_a_name_is_not_can_driver(symbol: str) -> None:
    """Wi-Fi scan functions are not the CAN driver."""
    assert make_analyzer()._identify_component(symbol) != "can_driver"


@pytest.mark.parametrize(
    ("symbol", "expected"),
    [
        # W5500 Ethernet PHY, not the Wi-Fi radio
        ("phy_wiznet_get_link", "ethernet_phy"),
        ("w5500_phy_reset", "ethernet_phy"),
        ("emac_wiznet_read_phy_reg", "ethernet_phy"),
        ("phy_lan87xx_init", "ethernet_phy"),
        ("eth_phy_reg_read", "ethernet_phy"),
        ("eth_on_state_changed", "ethernet_phy"),
        # Flash chip drivers and chip info
        ("esp_flash_chip_generic", "flash_ops"),
        ("chip_name", "spi_flash"),
        ("esp_chip_info", "chip_specific"),
        # App image and startup code ("app_" holds "pp_")
        ("app_main", "app_framework"),
        ("esp_flash_app_init", "flash_ops"),
        ("process_segments", "elf_loader"),
        # GDMA channels and sleep_modes.c s_config
        ("gdma_del_rx_channel", "other"),
        ("s_config", "other"),
        # Radio and Wi-Fi symbols the narrower patterns still catch
        ("ram_chip_v6_rx_init", "phy_radio"),
        ("rom1_chip_i2c_readReg", "phy_radio"),
        ("rx_chan_dc_sort", "phy_radio"),
        ("pp_post", "wifi_phy_pp"),
        ("g_pp_tx_pkt_num", "wifi_phy_pp"),
        ("scan_reset_default_app_params", "wifi_stack"),
        ("cipher_type_map_supp_to_public", "wifi_stack"),
    ],
)
def test_radio_category_boundaries(symbol: str, expected: str) -> None:
    assert make_analyzer()._identify_component(symbol) == expected
