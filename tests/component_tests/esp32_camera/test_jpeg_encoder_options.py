"""Tests for the esp32_camera JPEG encoder options of converted pixel formats."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.const import CONF_JPEG_QUALITY, CONF_PIXEL_FORMAT
from esphome.components.esp32_camera import (
    CONF_JPEG_CHROMA_SUBSAMPLING,
    CONF_RGB565_BYTE_ORDER,
    validate_jpeg_chroma_subsampling,
    validate_jpeg_conversion_options,
)
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.yaml_util import load_yaml

BASE = """
esphome:
  name: test
esp32:
  board: esp32cam
logger:
psram:
i2c:
  id: camera_bus
  sda: 26
  scl: 27
esp32_camera:
  id: cam
  name: Camera
  data_pins: [5, 18, 19, 21, 36, 39, 34, 35]
  vsync_pin: 25
  href_pin: 23
  pixel_clock_pin: 22
  external_clock:
    pin: 0
    frequency: 20MHz
  i2c_id: camera_bus
  power_down_pin: 32
"""


CONVERTED = "  pixel_format: RGB565\n  jpeg_quality: 20\n"
CHROMA_422 = '  jpeg_chroma_subsampling: "4:2:2"\n'
CHROMA_444 = '  jpeg_chroma_subsampling: "4:4:4"\n'
LITTLE_ENDIAN = "  rgb565_byte_order: LITTLE_ENDIAN\n"
BIG_ENDIAN = "  rgb565_byte_order: big_endian\n"


@pytest.mark.parametrize(
    ("options", "chroma", "big_endian"),
    [
        (CONVERTED, None, None),
        (CONVERTED + CHROMA_422, "CHROMA_422", None),
        (CONVERTED + LITTLE_ENDIAN, None, "false"),
        (CONVERTED + CHROMA_444 + BIG_ENDIAN, "CHROMA_444", "true"),
    ],
)
def test_jpeg_encoder_options_codegen(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    options: str,
    chroma: str | None,
    big_endian: str | None,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(BASE + options)
    main_cpp = generate_main(path)

    if chroma is None:
        assert "set_jpeg_chroma_subsampling" not in main_cpp
    else:
        assert f"cam->set_jpeg_chroma_subsampling({chroma});" in main_cpp
    if big_endian is None:
        assert "set_rgb565_big_endian" not in main_cpp
    else:
        assert f"cam->set_rgb565_big_endian({big_endian});" in main_cpp
    defines = {d.name for d in CORE.defines}
    assert "USE_ESP32_CAMERA_JPEG_CONVERSION" in defines
    assert ("USE_ESP32_CAMERA_JPEG_ENCODER_OPTIONS" in defines) == (
        chroma is not None or big_endian is not None
    )


@pytest.mark.parametrize(
    ("config", "message"),
    [
        # Nothing is converted to JPEG
        (
            {
                CONF_PIXEL_FORMAT: "JPEG",
                CONF_JPEG_QUALITY: 10,
                CONF_JPEG_CHROMA_SUBSAMPLING: "x",
            },
            "only applies",
        ),
        (
            {
                CONF_PIXEL_FORMAT: "RGB565",
                CONF_JPEG_QUALITY: 0,
                CONF_RGB565_BYTE_ORDER: "x",
            },
            "only applies",
        ),
        # The byte order only applies to RGB565
        (
            {
                CONF_PIXEL_FORMAT: "YUV422",
                CONF_JPEG_QUALITY: 20,
                CONF_RGB565_BYTE_ORDER: "x",
            },
            "only applies",
        ),
        # Grayscale has no color to subsample
        (
            {
                CONF_PIXEL_FORMAT: "GRAYSCALE",
                CONF_JPEG_QUALITY: 20,
                CONF_JPEG_CHROMA_SUBSAMPLING: "x",
            },
            "does nothing",
        ),
    ],
)
def test_jpeg_encoder_options_rejected(config: dict, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        validate_jpeg_conversion_options(config)


@pytest.mark.parametrize("value", ["4:4:4", "4:2:2", "4:2:0"])
def test_jpeg_chroma_subsampling_unquoted(tmp_path: Path, value: str) -> None:
    """YAML reads an unquoted value as a base-60 integer; the error asks for quotes."""
    path = tmp_path / "test.yaml"
    path.write_text(f'unquoted: {value}\nquoted: "{value}"\n')
    loaded = load_yaml(path)
    assert isinstance(loaded["unquoted"], int)
    with pytest.raises(cv.Invalid, match=f'quotes, for example "{value}"'):
        validate_jpeg_chroma_subsampling(loaded["unquoted"])
    assert validate_jpeg_chroma_subsampling(loaded["quoted"]) == value
