"""Tests for mipi_csi's final validation against a MIPI-DSI display."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import final_validate
from esphome.components.esp32 import (
    CONF_EXECUTE_FROM_PSRAM,
    CONF_SDKCONFIG_OPTIONS,
    KEY_SDKCONFIG_OPTIONS,
)
from esphome.components.mipi_csi import FINAL_VALIDATE_SCHEMA
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import CONF_ADVANCED, CONF_FRAMEWORK, CONF_PLATFORM, KEY_ESP32
from esphome.core import CORE


def _final_validate(
    *,
    displays: list[str],
    execute_from_psram: bool,
    sdkconfig_options: dict[str, str] | None = None,
) -> None:
    """Final-validate a camera in a full config with these display platforms."""
    full = Config()
    full[KEY_ESP32] = {
        CONF_FRAMEWORK: {
            CONF_ADVANCED: {CONF_EXECUTE_FROM_PSRAM: execute_from_psram},
            CONF_SDKCONFIG_OPTIONS: sdkconfig_options or {},
        }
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


def test_camera_with_dsi_display_cache_safe_override_is_rejected() -> None:
    with pytest.raises(
        cv.Invalid, match="'CONFIG_LCD_DSI_ISR_CACHE_SAFE' to be disabled"
    ):
        _final_validate(
            displays=["mipi_dsi"],
            execute_from_psram=True,
            sdkconfig_options={"CONFIG_LCD_DSI_ISR_CACHE_SAFE": "y"},
        )


def test_camera_with_dsi_display_cache_safe_off_override() -> None:
    _final_validate(
        displays=["mipi_dsi"],
        execute_from_psram=True,
        sdkconfig_options={"CONFIG_LCD_DSI_ISR_CACHE_SAFE": "n"},
    )


def test_camera_with_dsi_display_generated_settings(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """Camera, DSI display and code in PSRAM: neither interrupt is made cache safe."""
    generate_main(component_fixture_path("dsi_display.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_SPIRAM_XIP_FROM_PSRAM") is True
    assert "CONFIG_CAM_CTLR_MIPI_CSI_ISR_CACHE_SAFE" not in sdkconfig
    assert "CONFIG_LCD_DSI_ISR_CACHE_SAFE" not in sdkconfig
