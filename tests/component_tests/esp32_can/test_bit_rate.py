"""Tests for the esp32_can bit rate validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import VARIANT_ESP32
import esphome.components.esp32_can.canbus as canbus_module
from esphome.components.esp32_can.canbus import validate_bit_rate


@pytest.fixture
def esp32_variant(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(canbus_module, "get_esp32_variant", lambda *_: VARIANT_ESP32)


def test_accepts_a_supported_bit_rate(esp32_variant) -> None:
    assert validate_bit_rate("125KBPS") is not None


def test_rejects_an_unsupported_bit_rate(esp32_variant) -> None:
    with pytest.raises(cv.Invalid, match="not supported"):
        validate_bit_rate("999KBPS")


@pytest.mark.parametrize(
    "value",
    [
        125,
        None,
        ["125KBPS"],
    ],
)
def test_rejects_non_string_bit_rates(value: object, esp32_variant) -> None:
    with pytest.raises(cv.Invalid):
        validate_bit_rate(value)
