"""Tests for spi_peripheral's per-variant slot size."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import spi_peripheral
from esphome.components.esp32.const import VARIANT_ESP32, VARIANT_ESP32S3


@pytest.mark.parametrize(
    ("board", "pins", "slot_size"),
    [
        # The original ESP32 ends a transaction when the slot is full, so it gets full-size slots.
        ("esp32dev", (23, 19, 18, 5), 64),
        ("esp32-s3-devkitc-1", (11, 13, 12, 10), 12),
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
    assert f"SPI_MODE_0, 8, {slot_size}, 2, 33, SPI2_HOST" in main_cpp
    # Receive and transmit slots, the staged and the restart bytes, then 33 receive records of 12 bytes.
    assert (
        f"peripheral_bus_buffer__pstorage[{2 * slot_size * 2 + 2 * 8 + 33 * 12}]"
        in main_cpp
    )


@pytest.mark.parametrize(
    ("variant", "transaction_size", "slot_size"),
    [
        (VARIANT_ESP32, 1, 64),
        (VARIANT_ESP32S3, 1, 4),
        (VARIANT_ESP32S3, 3, 4),
        (VARIANT_ESP32S3, 4, 8),
        (VARIANT_ESP32S3, 63, 64),
        (VARIANT_ESP32S3, 64, 64),
    ],
)
def test_slot_is_larger_than_the_transaction(
    variant: str, transaction_size: int, slot_size: int
) -> None:
    assert spi_peripheral._slot_size(variant, transaction_size) == slot_size
