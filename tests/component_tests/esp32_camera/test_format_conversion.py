"""Tests for the esp32_camera ESP32-S3 hardware format conversion."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.config import read_config
from esphome.core import CORE

CAMERA = """
logger:
i2c:
  id: camera_bus
  sda: 1
  scl: 2
esp32_camera:
  id: cam
  name: Camera
  data_pins: [11, 12, 13, 14, 15, 16, 17, 18]
  vsync_pin: 6
  href_pin: 7
  pixel_clock_pin: 5
  external_clock:
    pin: 4
    frequency: 20MHz
  i2c_id: camera_bus
"""
S3 = "esphome:\n  name: test\nesp32:\n  variant: esp32s3\n  framework:\n    type: esp-idf\npsram:\n  mode: quad\n"
ESP32 = "esphome:\n  name: test\nesp32:\n  variant: esp32\n  framework:\n    type: esp-idf\npsram:\n"
CONVERSION = "  format_conversion: YUV422_TO_RGB565\n"
YUV422 = "  pixel_format: YUV422\n"


def test_format_conversion_codegen(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(S3 + CAMERA + YUV422 + CONVERSION)
    main_cpp = generate_main(path)

    assert "cam->set_format_conversion(YUV422_TO_RGB565);" in main_cpp
    assert "USE_ESP32_CAMERA_FORMAT_CONVERSION" in {d.name for d in CORE.defines}
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig["CONFIG_CAMERA_CONVERTER_ENABLED"] is True


def test_format_conversion_rgb565_byte_order(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """The converted RGB565 frames go to the JPEG encoder, so their byte order can be set."""
    path = tmp_path / "test.yaml"
    path.write_text(
        S3
        + CAMERA
        + YUV422
        + CONVERSION
        + "  jpeg_quality: 20\n  rgb565_byte_order: little_endian\n"
    )
    main_cpp = generate_main(path)

    assert "cam->set_rgb565_big_endian(false);" in main_cpp


@pytest.mark.parametrize(
    ("config", "error"),
    [
        pytest.param(
            ESP32 + CAMERA + YUV422 + CONVERSION,
            "is only available on ESP32S3",
            id="esp32",
        ),
        pytest.param(S3 + CAMERA + CONVERSION, "set 'pixel_format: YUV422'", id="jpeg"),
        pytest.param(
            S3 + CAMERA + "  pixel_format: RGB565\n" + CONVERSION,
            "set 'pixel_format: YUV422'",
            id="rgb565",
        ),
    ],
)
def test_format_conversion_rejected(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], config: str, error: str
) -> None:
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(config)
    assert read_config({}) is None
    assert error in capsys.readouterr().out
