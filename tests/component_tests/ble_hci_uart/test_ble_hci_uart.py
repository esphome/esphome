"""Tests for the ble_hci_uart config validation."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import load_config
from esphome.const import CONF_TX_POWER
from esphome.core import CORE


def test_valid_config(component_config_path: Callable[[str], Path]) -> None:
    CORE.config_path = component_config_path("valid.yaml")
    config = load_config({})
    assert not config.errors
    # The external controller sets its own transmit power
    assert CONF_TX_POWER not in config["esp32_ble_beacon"]


@pytest.mark.parametrize(
    ("file_name", "expected_error"),
    [
        ("flow_control_pin.yaml", "flow_control_pin is for RS485"),
        ("rx_timeout_zero.yaml", "needs a rx_timeout above 0"),
        ("no_esp32_ble.yaml", "requires component esp32_ble"),
        (
            "with_esp32_hosted.yaml",
            "cannot be used together with component esp32_hosted",
        ),
        ("beacon_tx_power.yaml", "not compatible with component ble_hci_uart"),
    ],
)
def test_invalid_config(
    component_config_path: Callable[[str], Path],
    file_name: str,
    expected_error: str,
) -> None:
    CORE.config_path = component_config_path(file_name)
    errors = load_config({}).errors
    assert any(expected_error in str(error) for error in errors), errors
