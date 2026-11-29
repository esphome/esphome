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


@pytest.mark.parametrize(
    ("displays", "execute_from_psram", "sdkconfig_options"),
    [
        pytest.param([], False, None, id="no_display_from_flash"),
        pytest.param([], True, None, id="no_display_from_psram"),
        pytest.param(["mipi_spi"], False, None, id="other_display_from_flash"),
        pytest.param(["mipi_dsi"], True, None, id="dsi_from_psram"),
        pytest.param(
            ["mipi_dsi"],
            True,
            {"CONFIG_LCD_DSI_ISR_CACHE_SAFE": "n"},
            id="dsi_cache_safe_off_override",
        ),
    ],
)
def test_accepted(
    displays: list[str],
    execute_from_psram: bool,
    sdkconfig_options: dict[str, str] | None,
) -> None:
    _final_validate(
        displays=displays,
        execute_from_psram=execute_from_psram,
        sdkconfig_options=sdkconfig_options,
    )


@pytest.mark.parametrize(
    ("displays", "execute_from_psram", "sdkconfig_options", "match"),
    [
        pytest.param(
            ["mipi_dsi"],
            False,
            None,
            "requires the firmware to run from PSRAM",
            id="dsi_from_flash",
        ),
        pytest.param(
            ["mipi_spi", "mipi_dsi"],
            False,
            None,
            "requires the firmware to run from PSRAM",
            id="dsi_and_other_from_flash",
        ),
        pytest.param(
            ["mipi_dsi"],
            True,
            {"CONFIG_LCD_DSI_ISR_CACHE_SAFE": "y"},
            "'CONFIG_LCD_DSI_ISR_CACHE_SAFE' to be disabled",
            id="dsi_cache_safe_override",
        ),
    ],
)
def test_rejected(
    displays: list[str],
    execute_from_psram: bool,
    sdkconfig_options: dict[str, str] | None,
    match: str,
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        _final_validate(
            displays=displays,
            execute_from_psram=execute_from_psram,
            sdkconfig_options=sdkconfig_options,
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
