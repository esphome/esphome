"""Tests for the validation of the esp32_camera jpeg_buffer_size option."""

import pytest

from esphome.components.const import CONF_PIXEL_FORMAT
from esphome.components.esp32_camera import (
    CONF_JPEG_BUFFER_SIZE,
    validate_jpeg_buffer_size,
)
import esphome.config_validation as cv


@pytest.mark.parametrize(
    "config",
    [
        {CONF_PIXEL_FORMAT: "JPEG", CONF_JPEG_BUFFER_SIZE: 128000},
        {CONF_PIXEL_FORMAT: "JPEG"},
        {CONF_PIXEL_FORMAT: "RGB565"},
    ],
)
def test_jpeg_buffer_size_accepted(config: dict) -> None:
    assert validate_jpeg_buffer_size(config) is config


@pytest.mark.parametrize("pixel_format", ["RGB565", "YUV422", "GRAYSCALE"])
def test_jpeg_buffer_size_rejected_for_other_formats(pixel_format: str) -> None:
    with pytest.raises(cv.Invalid, match="only applies to the JPEG pixel format"):
        validate_jpeg_buffer_size(
            {CONF_PIXEL_FORMAT: pixel_format, CONF_JPEG_BUFFER_SIZE: 128000}
        )
