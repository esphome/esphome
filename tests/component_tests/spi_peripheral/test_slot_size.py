"""Tests for spi_peripheral's per-variant slot size."""

from collections.abc import Callable
from pathlib import Path

import pytest


@pytest.mark.parametrize(
    ("board", "pins", "slot_size"),
    [
        # The original ESP32 ends a transaction when the slot is full, so it gets full-size slots.
        ("esp32dev", (23, 19, 18, 5), 64),
        ("esp32-s3-devkitc-1", (11, 13, 12, 10), 8),
    ],
)
def test_slot_size(
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
    board: str,
    pins: tuple[int, int, int, int],
    slot_size: int,
) -> None:
    mosi, miso, clk, cs = pins
    path = tmp_path / "test.yaml"
    path.write_text(
        f"""
esphome:
  name: test
esp32:
  board: {board}
  framework:
    type: esp-idf
spi_peripheral:
  id: peripheral_bus
  mosi_pin: GPIO{mosi}
  miso_pin: GPIO{miso}
  clk_pin: GPIO{clk}
  cs_pin: GPIO{cs}
  transaction_size: 8
  queue_depth: 2
"""
    )
    main_cpp = generate_main(path)
    assert f"SPI_MODE_0, 8, {slot_size}, 2, SPI2_HOST" in main_cpp
    assert f"peripheral_bus_buffer__pstorage[{2 * slot_size * 2}]" in main_cpp
