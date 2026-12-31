"""Tests for the TLC59208F device table."""

import pytest

from esphome.components.tlc59208f import CONFIG_SCHEMA, channel_count
from esphome.types import ConfigType


def _hub(**overrides: object) -> ConfigType:
    return CONFIG_SCHEMA({"id": "hub", **overrides})


@pytest.mark.parametrize(
    ("overrides", "device", "address", "channels"),
    [
        ({}, "TLC59208F", 0x20, 8),
        ({"device": "tlc59208f"}, "TLC59208F", 0x20, 8),
        ({"device": "PCA9635"}, "PCA9635", 0x60, 16),
        ({"device": "PCA9635", "address": 0x05}, "PCA9635", 0x05, 16),
    ],
)
def test_device_defaults(
    overrides: dict, device: str, address: int, channels: int
) -> None:
    config = _hub(**overrides)
    assert config["device"] == device
    assert config["address"] == address
    assert channel_count(config) == channels
