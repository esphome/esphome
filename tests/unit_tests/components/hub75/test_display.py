"""Tests for the hub75 display config validation."""

import logging
from typing import Any

import pytest

from esphome import config as esphome_config
from esphome.components.esp32.const import KEY_BOARD
from esphome.components.hub75 import display
import esphome.config_validation as cv
from esphome.const import (
    KEY_CORE,
    KEY_ESP32,
    KEY_FRAMEWORK_VERSION,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    KEY_VARIANT,
)
from esphome.core import CORE
from esphome.schema_extractors import SCHEMA_EXTRACT
from esphome.types import ConfigType

PINS = {
    "r1_pin": 1,
    "g1_pin": 2,
    "b1_pin": 4,
    "r2_pin": 5,
    "g2_pin": 6,
    "b2_pin": 7,
    "a_pin": 8,
    "b_pin": 9,
    "c_pin": 10,
    "d_pin": 11,
    "e_pin": 12,
    "lat_pin": 13,
    "oe_pin": 14,
    "clk_pin": 15,
}


@pytest.fixture(autouse=True)
def esp32_s3_core() -> None:
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
        KEY_FRAMEWORK_VERSION: cv.Version(5, 5, 3),
    }
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32S3", KEY_BOARD: "esp32-s3-devkitc-1"}
    esphome_config.path_context.set([])


def _validate(without: tuple[str, ...] = (), **options: Any) -> ConfigType:
    config = {"panel_width": 64, "panel_height": 32, **PINS, **options}
    for key in without:
        del config[key]
    return display.CONFIG_SCHEMA(config)


def test_schema_extract_includes_deprecated_scan_wirings() -> None:
    values = display._validate_scan_wiring(SCHEMA_EXTRACT)
    assert set(display.SCAN_WIRINGS) <= set(values)
    assert set(display.DEPRECATED_SCAN_WIRINGS) <= set(values)


@pytest.mark.parametrize(("old", "new"), display.DEPRECATED_SCAN_WIRINGS.items())
def test_deprecated_scan_wiring_is_renamed(
    old: str, new: str, caplog: pytest.LogCaptureFixture
) -> None:
    with caplog.at_level(logging.WARNING):
        value = display._validate_scan_wiring(old.lower())
    assert value == new
    assert value.enum_value is display.SCAN_WIRINGS[new]
    assert "deprecated" in caplog.text


@pytest.mark.parametrize(
    "options",
    [
        pytest.param({}, id="standard"),
        pytest.param({"scan_flags": []}, id="standard_empty_scan_flags"),
        pytest.param({"scan_wiring": "SCAN_1_8_32PX_INTERLEAVED"}, id="four_scan"),
        pytest.param({"scan_wiring": "SCAN_1_8_32PX_HIGH"}, id="four_scan_old_name"),
        pytest.param(
            {
                "scan_rate": 4,
                "scan_segment_width": 16,
                "scan_flags": ["reverse_slots", "alternate_segments"],
            },
            id="eight_scan_custom",
        ),
        pytest.param(
            {"panel_height": 64, "scan_wiring": "SCAN_1_16_64PX_BITSWAP"},
            id="bitswap",
        ),
        pytest.param(
            {"panel_height": 40, "scan_wiring": "SCAN_1_10_40PX_FULL"}, id="40px"
        ),
        pytest.param({"panel_width": 64, "layout_cols": 4}, id="chain"),
    ],
)
def test_valid_scan_config(options: dict[str, Any]) -> None:
    _validate(**options)


@pytest.mark.parametrize(
    ("options", "without"),
    [
        pytest.param({}, ("e_pin",), id="binary_16_rows_without_e"),
        pytest.param({"panel_height": 16}, ("d_pin", "e_pin"), id="binary_8_rows"),
        pytest.param({"row_decoder": "sm5368"}, ("d_pin", "e_pin"), id="sm5368"),
        pytest.param(
            {"panel_height": 4, "row_decoder": "direct"},
            ("c_pin", "d_pin", "e_pin"),
            id="direct_2_rows",
        ),
        pytest.param(
            {"panel_height": 8, "row_decoder": "direct"},
            ("e_pin",),
            id="direct_4_rows",
        ),
    ],
)
def test_unused_address_pins_can_be_omitted(
    options: dict[str, Any], without: tuple[str, ...]
) -> None:
    config = _validate(without, **options)
    for key in without:
        assert key not in config


@pytest.mark.parametrize(
    ("options", "without", "match"),
    [
        pytest.param({"panel_width": 0}, (), "higher than 0", id="zero_width"),
        pytest.param({"panel_height": 0}, (), "higher than 0", id="zero_height"),
        pytest.param(
            {"panel_width": 0, "scan_wiring": "SCAN_1_8_32PX_INTERLEAVED"},
            (),
            "higher than 0",
            id="zero_width_four_scan",
        ),
        pytest.param({"layout_cols": 0}, (), "higher than 0", id="zero_layout_cols"),
        pytest.param({"layout_rows": 0}, (), "higher than 0", id="zero_layout_rows"),
        pytest.param(
            {"scan_flags": ["reverse_slots"]},
            (),
            "scan_flags needs a four- or eight-scan panel",
            id="scan_flags_on_two_scan",
        ),
        pytest.param(
            {"scan_segment_width": 16},
            (),
            "scan_segment_width needs a four- or eight-scan panel",
            id="segment_width_on_two_scan",
        ),
        pytest.param(
            {"scan_wiring": "SCAN_1_8_32PX_INTERLEAVED", "scan_rate": 4},
            (),
            "does not match scan_wiring",
            id="scan_rate_mismatch",
        ),
        pytest.param(
            {"scan_rate": 5}, (), "scan_rate must be panel_height", id="scan_rate_odd"
        ),
        pytest.param(
            {"panel_height": 2, "scan_wiring": "SCAN_1_4_16PX_FULL"},
            (),
            "too small",
            id="height_too_small",
        ),
        pytest.param(
            {"panel_height": 128}, (), "supports at most 32", id="binary_too_tall"
        ),
        pytest.param(
            {"panel_width": 40000, "layout_cols": 2},
            (),
            "too wide",
            id="chain_too_wide",
        ),
        pytest.param({"panel_height": 31}, (), "must be even", id="odd_height"),
        pytest.param(
            {"scan_rate": 8, "scan_segment_width": 24},
            (),
            "must divide panel_width",
            id="segment_width_not_divisor",
        ),
        pytest.param(
            {"panel_width": 62, "scan_wiring": "SCAN_1_8_32PX_INTERLEAVED"},
            (),
            "Set scan_segment_width",
            id="default_segment_not_divisor",
        ),
        pytest.param(
            {"scan_rate": 8, "scan_flags": ["alternate_segments"]},
            (),
            "alternate_segments needs",
            id="alternate_segments_full_width",
        ),
        pytest.param(
            {"panel_height": 512, "scan_rate": 128, "row_decoder": "sm5368"},
            (),
            "at most 256 rows",
            id="folded_too_tall",
        ),
        pytest.param(
            {"panel_height": 32, "scan_wiring": "SCAN_1_10_40PX_FULL"},
            (),
            "does not fit panel_height",
            id="wiring_does_not_fit",
        ),
        pytest.param(
            {"panel_height": 64}, ("e_pin",), r"missing e_pin", id="binary_needs_e"
        ),
        pytest.param({}, ("d_pin",), r"missing d_pin", id="binary_needs_d"),
        pytest.param(
            {"row_decoder": "sm5368"}, ("c_pin",), r"missing c_pin", id="sm5368_needs_c"
        ),
        pytest.param(
            {"panel_height": 8, "row_decoder": "direct"},
            ("d_pin",),
            r"missing d_pin",
            id="direct_4_rows_needs_d",
        ),
        pytest.param(
            {"row_decoder": "direct"},
            (),
            "needs a panel with 2 or 4 row addresses",
            id="direct_too_many_rows",
        ),
    ],
)
def test_invalid_scan_config(
    options: dict[str, Any], without: tuple[str, ...], match: str
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        _validate(without, **options)


def test_unused_pins_generate_minus_one() -> None:
    class Pin:
        def __init__(self, name: str) -> None:
            self.name = name

        def get_pin(self) -> str:
            return f"{self.name}->get_pin()"

    struct = str(display._build_pins_struct({key: Pin(key) for key in ("a", "b")}))
    assert ".a = static_cast<int8_t>(a->get_pin())" in struct
    assert ".c = -1" in struct
    assert ".clk = -1" in struct
