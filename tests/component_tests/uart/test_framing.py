"""Tests for the framing= shortcut of final_validate_device_schema."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components import uart
from esphome.components.const import CONF_DATA_BITS, CONF_PARITY, CONF_STOP_BITS
from esphome.config import Config
from esphome.const import CONF_BAUD_RATE, CONF_ID, CONF_UART_ID, PlatformFramework
from esphome.core import ID
from tests.component_tests.types import SetCoreConfigCallable


def _full_config(data_bits: int, parity: str, stop_bits: int | str) -> Config:
    full = Config()
    full["uart"] = [
        {
            CONF_ID: ID("bus"),
            CONF_BAUD_RATE: 9600,
            CONF_DATA_BITS: data_bits,
            CONF_PARITY: parity,
            CONF_STOP_BITS: stop_bits,
        }
    ]
    full.declare_ids.append((full["uart"][0][CONF_ID], ["uart", 0, CONF_ID]))
    return full


def _check(**settings: Any) -> dict[str, Any]:
    return uart.final_validate_device_schema("test_device", **settings)(
        {CONF_UART_ID: ID("bus")}
    )


@pytest.mark.parametrize(
    ("framing", "bus"),
    [
        (uart.Framing.F_8N1, (8, "NONE", 1)),
        (uart.Framing.F_8E1, (8, "EVEN", 1)),
        (uart.Framing.F_8N2, (8, "NONE", 2)),
        (uart.Framing.F_7E1, (7, "EVEN", 1)),
        # usb_uart channels store stop bits as strings.
        (uart.Framing.F_8N1, (8, "NONE", "1")),
    ],
)
def test_framing_accepts_its_own_settings(
    set_core_config: SetCoreConfigCallable,
    framing: uart.Framing,
    bus: tuple[int, str, int | str],
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config(*bus))
    _check(framing=framing)


@pytest.mark.parametrize(
    ("framing", "bus", "message"),
    [
        (uart.Framing.F_8N1, (7, "NONE", 1), "requires 8 data bits"),
        (uart.Framing.F_8N1, (8, "EVEN", 1), "requires parity NONE"),
        (uart.Framing.F_8N1, (8, "NONE", 2), "requires 1 stop bits"),
        (uart.Framing.F_8E1, (8, "NONE", 1), "requires parity EVEN"),
        (uart.Framing.F_8N2, (8, "NONE", 1), "requires 2 stop bits"),
        (uart.Framing.F_7E1, (8, "EVEN", 1), "requires 7 data bits"),
    ],
)
def test_framing_reports_the_same_errors(
    set_core_config: SetCoreConfigCallable,
    framing: uart.Framing,
    bus: tuple[int, str, int],
    message: str,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config(*bus))
    with pytest.raises(cv.Invalid, match=message):
        _check(framing=framing)


@pytest.mark.parametrize(
    "extra", [{"data_bits": 8}, {"parity": "NONE"}, {"stop_bits": 1}]
)
def test_framing_with_separate_settings_is_rejected(extra: dict[str, Any]) -> None:
    with pytest.raises(ValueError, match="framing cannot be combined"):
        uart.final_validate_device_schema(
            "test_device", framing=uart.Framing.F_8N1, **extra
        )


def test_partial_settings_check_only_what_is_given(
    set_core_config: SetCoreConfigCallable,
) -> None:
    # 7 data bits is not checked when only parity and stop bits are pinned.
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config(7, "NONE", 1))
    _check(parity="NONE", stop_bits=1)
    with pytest.raises(cv.Invalid, match="requires parity EVEN"):
        _check(parity="EVEN", stop_bits=1)
