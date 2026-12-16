"""Tests for the mipi_rgb pixel_mode option."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

_YAML = """
esphome:
  name: mipi-rgb-pixel-mode-test
esp32:
  board: esp32-s3-devkitc-1
  framework:
    type: esp-idf
psram:
  mode: octal
spi:
  id: spi_bus
  clk_pin: 10
  mosi_pin: 11
display:
  - platform: mipi_rgb
    id: test_display
    spi_id: spi_bus
    model: MAKERFABS-4
    pixel_mode: {pixel_mode}
"""


@pytest.mark.parametrize(
    ("pixel_mode", "value"),
    [
        ("16bit", 0x55),
        ("18bit", 0x66),
        ("24bit", 0x77),
        ("24", 0x77),
    ],
)
def test_pixel_mode_sets_pixfmt(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    pixel_mode: str,
    value: int,
) -> None:
    yaml_file = tmp_path / "pixel_mode.yaml"
    yaml_file.write_text(_YAML.format(pixel_mode=pixel_mode))

    main_cpp = generate_main(yaml_file)

    table = re.search(
        r"static constexpr uint8_t \w+\[\] PROGMEM = \{([^;]*)\};", main_cpp
    )
    assert table is not None
    # PIXFMT (0x3A) with one data byte
    assert f" 58, 1, {value}," in table.group(1)
