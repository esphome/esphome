"""Tests for the TLC59208F device table and channel limits."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.tlc59208f import CONFIG_SCHEMA, channel_count
from esphome.config import load_config
from esphome.core import CORE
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


def test_channels_in_range(component_config_path: Callable[[str], Path]) -> None:
    """Channel 7 on a TLC59208F and 8 and 15 on a PCA9635 hub on the same bus."""
    CORE.config_path = component_config_path("channels_in_range.yaml")
    assert not load_config({}).errors


def test_channel_8_on_tlc59208f(component_config_path: Callable[[str], Path]) -> None:
    """The limit comes from the hub the output names, not the largest device."""
    CORE.config_path = component_config_path("channel_8_on_tlc59208f.yaml")
    errors = load_config({}).errors
    assert len(errors) == 1
    assert "must be less than 8" in str(errors[0])
    assert errors[0].path[-1] == "channel"
