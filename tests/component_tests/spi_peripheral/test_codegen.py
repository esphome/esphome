"""Tests for the code spi_peripheral generates from its options."""

from collections.abc import Callable
from pathlib import Path

import pytest


@pytest.mark.parametrize(
    ("option", "expected"),
    [("", False), ("  clk_glitch_filter: true\n", True)],
)
def test_clk_glitch_filter_is_only_set_when_enabled(
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
    option: str,
    expected: bool,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        f"""
esphome:
  name: test
esp32:
  board: esp32-s3-devkitc-1
  framework:
    type: esp-idf
spi_peripheral:
  id: peripheral_bus
  mosi_pin: GPIO11
  miso_pin: GPIO13
  clk_pin: GPIO12
  cs_pin: GPIO10
{option}"""
    )
    main_cpp = generate_main(path)
    assert ("peripheral_bus->set_clk_glitch_filter(true)" in main_cpp) is expected
