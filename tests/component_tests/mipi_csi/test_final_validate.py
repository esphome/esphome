"""Tests for mipi_csi's final validation against a MIPI-DSI display."""

from __future__ import annotations

import pytest

from esphome import final_validate
from esphome.components.esp32 import CONF_EXECUTE_FROM_PSRAM
from esphome.components.mipi_csi import FINAL_VALIDATE_SCHEMA
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import CONF_ADVANCED, CONF_FRAMEWORK, CONF_PLATFORM, KEY_ESP32


def _final_validate(*, displays: list[str], execute_from_psram: bool) -> None:
    """Final-validate a camera in a full config with these display platforms."""
    full = Config()
    full[KEY_ESP32] = {
        CONF_FRAMEWORK: {CONF_ADVANCED: {CONF_EXECUTE_FROM_PSRAM: execute_from_psram}}
    }
    if displays:
        full["display"] = [{CONF_PLATFORM: platform} for platform in displays]
    final_validate.full_config.set(full)
    FINAL_VALIDATE_SCHEMA({})


@pytest.mark.parametrize("execute_from_psram", [False, True])
def test_camera_without_display(execute_from_psram: bool) -> None:
    _final_validate(displays=[], execute_from_psram=execute_from_psram)


def test_camera_with_other_display_from_flash() -> None:
    _final_validate(displays=["mipi_spi"], execute_from_psram=False)


def test_camera_with_dsi_display_from_psram() -> None:
    _final_validate(displays=["mipi_dsi"], execute_from_psram=True)


@pytest.mark.parametrize("displays", [["mipi_dsi"], ["mipi_spi", "mipi_dsi"]])
def test_camera_with_dsi_display_from_flash_is_rejected(displays: list[str]) -> None:
    with pytest.raises(
        cv.Invalid,
        match="A MIPI-CSI camera with a MIPI-DSI display requires the firmware to run from PSRAM",
    ):
        _final_validate(displays=displays, execute_from_psram=False)
