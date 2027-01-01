"""Tests for moving the ESP32-P4 RMII data pins with rmii_pins."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest
from voluptuous import Invalid

from esphome import config_validation as cv, pins
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_IDF_VERSION,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32P4,
)
from esphome.components.ethernet import CONFIG_SCHEMA, _final_validate_rmii_pins
from esphome.const import PlatformFramework
from esphome.core import CORE

from ..types import SetCoreConfigCallable

_IP101_P4_CONFIG = {
    "type": "IP101",
    "mdc_pin": 31,
    "mdio_pin": 52,
    "clk": {"mode": "CLK_EXT_IN", "pin": 50},
}


def _set_core(set_core_config: SetCoreConfigCallable, variant: str, board: str) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={
            KEY_BOARD: board,
            KEY_VARIANT: variant,
            KEY_IDF_VERSION: cv.Version(5, 5, 3),
        },
    )
    CORE.name = "rmii-pins-test"


def _set_p4(set_core_config: SetCoreConfigCallable) -> None:
    _set_core(set_core_config, VARIANT_ESP32P4, "esp32-p4-evboard")


def test_main_cpp_sets_all_six_pins_with_defaults_for_the_rest(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """TXD0 and TXD1 are left out of the config, so they keep ESP-IDF's pads 34 and 35."""
    main_cpp = generate_main(component_config_path("rmii_pins_p4.yaml"))

    assert "set_rmii_data_pins(33, 34, 35, 51, 52, 47);" in main_cpp


def test_main_cpp_without_rmii_pins_sets_none(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("rmii_defaults.yaml"))

    assert "set_rmii_data_pins(" not in main_cpp


@pytest.mark.parametrize(
    ("rmii_pins", "match"),
    [
        (
            {"tx_en": 34},
            r"EMAC_TX_EN can only use GPIO33, GPIO40, GPIO49 on the ESP32-P4, not GPIO34",
        ),
        (
            {"txd1": 36},
            r"EMAC_TXD1 can only use GPIO35, GPIO42 on the ESP32-P4, not GPIO36",
        ),
        (
            {"rxd1": 54},
            r"EMAC_RXD1 can only use GPIO30, GPIO47, GPIO53 on the ESP32-P4, not GPIO54",
        ),
    ],
)
def test_rejects_a_pad_the_signal_cannot_use(
    set_core_config: SetCoreConfigCallable, rmii_pins: dict[str, int], match: str
) -> None:
    _set_p4(set_core_config)
    with pytest.raises(Invalid, match=match):
        CONFIG_SCHEMA({**_IP101_P4_CONFIG, "rmii_pins": rmii_pins})


def test_rejected_on_esp32_classic(set_core_config: SetCoreConfigCallable) -> None:
    """The classic ESP32 routes the RMII data signals to fixed pads."""
    _set_core(set_core_config, VARIANT_ESP32, "esp32dev")
    with pytest.raises(Invalid, match="'rmii_pins' is only supported on the ESP32-P4"):
        CONFIG_SCHEMA(
            {
                "type": "LAN8720",
                "mdc_pin": 23,
                "mdio_pin": 18,
                "clk": {"mode": "CLK_EXT_IN", "pin": 0},
                "rmii_pins": {"tx_en": 33},
            }
        )


def _use_pin(monkeypatch: pytest.MonkeyPatch, path: list[Any], number: int) -> None:
    monkeypatch.setattr(
        pins.PIN_SCHEMA_REGISTRY,
        "pins_used",
        {("esp32", None, number): [(path, None, {"number": number})]},
    )


@pytest.mark.parametrize(
    ("rmii_pins", "pin", "match"),
    [
        # The default TX_EN pad is free once rmii_pins moves TX_EN
        ({"tx_en": 33}, 49, None),
        # A moved signal reserves its new pad
        (
            {"crs_dv": 51},
            51,
            r"GPIO51 is used by Ethernet RMII \(EMAC_RX_CRS_DV\), set in 'rmii_pins'",
        ),
        # Without rmii_pins the defaults are reserved, and the error says they can move
        (
            None,
            49,
            r"GPIO49 is used by Ethernet RMII \(EMAC_TX_EN\), by default; 'rmii_pins' can move it",
        ),
    ],
)
def test_final_validate_checks_the_configured_pads(
    set_core_config: SetCoreConfigCallable,
    monkeypatch: pytest.MonkeyPatch,
    rmii_pins: dict[str, int] | None,
    pin: int,
    match: str | None,
) -> None:
    _set_p4(set_core_config)
    config = CONFIG_SCHEMA(
        _IP101_P4_CONFIG
        if rmii_pins is None
        else {**_IP101_P4_CONFIG, "rmii_pins": rmii_pins}
    )
    _use_pin(monkeypatch, ["output", 0, "pin"], pin)
    if match is None:
        _final_validate_rmii_pins(config)
    else:
        with pytest.raises(Invalid, match=match):
            _final_validate_rmii_pins(config)


def test_final_validate_skips_the_rmii_pins_entries(
    set_core_config: SetCoreConfigCallable, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The pins rmii_pins registers are the RMII pins themselves, not a conflict."""
    _set_p4(set_core_config)
    config = CONFIG_SCHEMA({**_IP101_P4_CONFIG, "rmii_pins": {"tx_en": 33}})
    _use_pin(monkeypatch, ["ethernet"], 33)
    _final_validate_rmii_pins(config)
