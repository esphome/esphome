"""Tests for the esp32_camera sensor image processing options."""

import pytest

from esphome.components.esp32_camera import CONF_AWB, CONF_WB_MODE, validate_awb_wb_mode
import esphome.config_validation as cv


@pytest.mark.parametrize(
    "config",
    [
        {CONF_WB_MODE: "AUTO"},
        {CONF_AWB: True, CONF_WB_MODE: "AUTO"},
        {CONF_AWB: False, CONF_WB_MODE: "SUNNY"},
        {CONF_WB_MODE: "OFFICE"},
    ],
)
def test_awb_with_compatible_wb_mode(config: dict) -> None:
    assert validate_awb_wb_mode(config) is config


@pytest.mark.parametrize("wb_mode", ["SUNNY", "CLOUDY", "OFFICE", "HOME"])
def test_awb_with_preset_rejected(wb_mode: str) -> None:
    with pytest.raises(cv.Invalid, match="cannot be combined"):
        validate_awb_wb_mode({CONF_AWB: True, CONF_WB_MODE: wb_mode})
