"""Tests for the cmt2300a config validation and its packet interface."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.components import cmt2300a
from esphome.components.cmt2300a import packet_interface
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import CONF_ID, PlatformFramework
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

MINIMAL = {
    "cs_pin": 4,
    "fifo_cs_pin": 5,
    "gpio2_pin": 19,
    "frequency": "868.3MHz",
    "sync_value": [0x2D, 0xD4],
}


@pytest.fixture(autouse=True)
def esp32(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32},
    )


def _validate(**options: Any) -> ConfigType:
    return cmt2300a.CONFIG_SCHEMA({**MINIMAL, **options})


def test_defaults() -> None:
    config = _validate()
    assert config["bitrate"] == 4800
    assert config["deviation"] == 5000
    assert config["crystal_tolerance"] == 20
    assert "pa_power" not in config


def test_either_interrupt_pin() -> None:
    config = {key: value for key, value in MINIMAL.items() if key != "gpio2_pin"}
    cmt2300a.CONFIG_SCHEMA({**config, "gpio3_pin": 16})
    with pytest.raises(cv.Invalid, match="gpio2_pin"):
        cmt2300a.CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    ("options", "message"),
    [
        ({"frequency": "600MHz"}, "only covers"),
        ({"bitrate": 100000, "deviation": "20kHz"}, "25000 to 200000 Hz"),
        ({"bitrate": 1000, "deviation": "16kHz"}, "250 to 15000 Hz"),
        ({"bitrate": 200000, "deviation": "160kHz"}, "50000 to 150000 Hz"),
        ({"pa_power": "12dBm"}, "one of -10, 13, 14 dBm"),
        ({"frequency": "315MHz", "pa_power": "13dBm"}, "only receive"),
        ({"pa_power": "13dBm", "preamble_size": 2000}, "ms to send"),
        ({"payload_length": 64}, "at most 63"),
        ({"gpio3_pin": 16}, "more than one"),
        ({"data_rate": "8MHz"}, "at most 5 MHz"),
    ],
)
def test_invalid(options: dict[str, Any], message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate(**options)


def _validate_link(radio: ConfigType) -> None:
    radio = {**radio, CONF_ID: ID("radio", is_declaration=True, type="cmt2300a")}
    full = Config()
    full["cmt2300a"] = [radio]
    full.declare_ids.append((radio[CONF_ID], ["cmt2300a", 0, CONF_ID]))
    token = fv.full_config.set(full)
    try:
        packet_interface.FINAL_VALIDATE_SCHEMA(
            packet_interface.CONFIG_SCHEMA({"cmt2300a_id": "radio"})
            | {"cmt2300a_id": ID("radio", is_declaration=False, type="cmt2300a")}
        )
    finally:
        fv.full_config.reset(token)


def test_link() -> None:
    """A link needs a radio that can send packets of varying length."""
    _validate_link(_validate(pa_power="13dBm"))
    with pytest.raises(cv.Invalid, match="needs a 'pa_power'"):
        _validate_link(_validate())
    with pytest.raises(cv.Invalid, match="'payload_length' must be 0"):
        _validate_link(_validate(pa_power="13dBm", payload_length=8))


def test_generated_code(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("packet_interface.yaml"))
    assert "set_pa_power(13)" in main_cpp
    # Registers 0x18 to 0x1A for 868.3 MHz
    assert "0x42, 0x55, 0x06" in main_cpp or "66, 85, 6" in main_cpp
