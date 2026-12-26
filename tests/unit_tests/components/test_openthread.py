"""Tests for OpenThread border router final validation."""

import pytest

from esphome.components.const import CONF_BORDER_ROUTER, CONF_DEVICE_TYPE
from esphome.components.openthread import _final_validate
from esphome.components.openthread.const import CONF_BACKBONE, CONF_RCP
import esphome.config_validation as cv
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_ENABLE_ON_BOOT,
    CONF_ETHERNET,
    CONF_HARDWARE_UART,
    CONF_LOGGER,
    CONF_NETWORKS,
    CONF_WIFI,
)
import esphome.final_validate as fv
from esphome.types import ConfigType


def _run_final_validate(config: ConfigType, full_config: ConfigType) -> None:
    token = fv.full_config.set(full_config)
    try:
        _final_validate(config)
    finally:
        fv.full_config.reset(token)


def _rcp_border_router_config() -> ConfigType:
    return {
        CONF_DEVICE_TYPE: "FTD",
        CONF_BORDER_ROUTER: {
            CONF_BACKBONE: CONF_ETHERNET,
            CONF_RCP: {CONF_BAUD_RATE: 460800},
        },
    }


def _base_ethernet_full_config() -> ConfigType:
    return {
        CONF_ETHERNET: {CONF_ENABLE_ON_BOOT: True},
    }


@pytest.mark.parametrize(
    "uart_config",
    [
        pytest.param(None, id="no_uart_key"),
        pytest.param([], id="auto_loaded_empty_uart"),
    ],
)
def test_rcp_allows_absent_or_empty_uart(uart_config: list | None) -> None:
    """RCP mode must allow auto-loaded empty uart lists (e.g. from usb_uart)."""
    full_config = _base_ethernet_full_config()
    if uart_config is not None:
        full_config["uart"] = uart_config
    _run_final_validate(_rcp_border_router_config(), full_config)


def test_rcp_rejects_hardware_uart_entries() -> None:
    """RCP mode must still reject configured hardware UART components."""
    full_config = {
        **_base_ethernet_full_config(),
        "uart": [{"id": "uart_bus", CONF_BAUD_RATE: 115200}],
    }
    with pytest.raises(cv.Invalid, match="dedicated Spinel UART driver"):
        _run_final_validate(_rcp_border_router_config(), full_config)


def test_rcp_rejects_logger_on_uart1() -> None:
    """RCP mode must still reject logger configured on UART1."""
    full_config = {
        **_base_ethernet_full_config(),
        CONF_LOGGER: {CONF_BAUD_RATE: 115200, CONF_HARDWARE_UART: "UART1"},
    }
    with pytest.raises(cv.Invalid, match="reserves UART1"):
        _run_final_validate(_rcp_border_router_config(), full_config)


def test_native_border_router_allows_hardware_uart() -> None:
    """Native-radio border router does not reserve Spinel UART1."""
    config: ConfigType = {
        CONF_DEVICE_TYPE: "FTD",
        CONF_BORDER_ROUTER: {},
    }
    full_config: ConfigType = {
        CONF_WIFI: {
            CONF_ENABLE_ON_BOOT: True,
            CONF_NETWORKS: [{"ssid": "test"}],
        },
        "uart": [{"id": "uart_bus", CONF_BAUD_RATE: 115200}],
    }
    _run_final_validate(config, full_config)
