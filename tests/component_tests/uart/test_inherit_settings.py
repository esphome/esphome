"""Tests for checking devices on a UART that runs with the settings of another one."""

import pytest

from esphome import codegen as cg, config_validation as cv
from esphome.components import uart
from esphome.components.const import CONF_DATA_BITS, CONF_PARITY, CONF_STOP_BITS
from esphome.config import Config
from esphome.const import CONF_BAUD_RATE, CONF_ID, CONF_UART_ID, PlatformFramework
from esphome.core import CORE, ID
from tests.component_tests.types import SetCoreConfigCallable


def _full_config() -> Config:
    """A hardware UART at 9600 baud and a UART without settings, as the ID pass leaves them."""
    full = Config()
    full["uart"] = [
        {
            CONF_ID: ID("pins"),
            CONF_BAUD_RATE: 9600,
            CONF_DATA_BITS: 8,
            CONF_PARITY: "NONE",
            CONF_STOP_BITS: 1,
        }
    ]
    full["forwarder"] = [{CONF_ID: ID("copy")}]
    full.declare_ids.append((full["uart"][0][CONF_ID], ["uart", 0, CONF_ID]))
    full.declare_ids.append((full["forwarder"][0][CONF_ID], ["forwarder", 0, CONF_ID]))
    return full


def _device(**settings) -> dict:
    return uart.final_validate_device_schema("test_device", **settings)(
        {CONF_UART_ID: ID("copy")}
    )


def test_settings_source_follows_every_hop() -> None:
    uart.inherit_settings(ID("a"), ID("b"))
    uart.inherit_settings(ID("b"), ID("pins"))
    assert str(uart._settings_source(ID("a"))) == "pins"
    assert str(uart._settings_source(ID("b"))) == "pins"
    assert uart._settings_source(ID("pins")) is None


def test_settings_source_ends_on_a_loop() -> None:
    uart.inherit_settings(ID("a"), ID("b"))
    uart.inherit_settings(ID("b"), ID("a"))
    # a -> b -> a: the walk stops where it started
    assert str(uart._settings_source(ID("a"))) == "a"


def test_settings_source_ends_on_a_self_loop() -> None:
    uart.inherit_settings(ID("a"), ID("a"))
    # a -> a: the walk stops at once
    assert str(uart._settings_source(ID("a"))) == "a"


def test_device_is_checked_against_the_source(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config())
    uart.inherit_settings(ID("copy"), ID("pins"))
    _device(baud_rate=9600, data_bits=8, parity="NONE", stop_bits=1)


def test_mismatch_is_reported_at_the_source(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config())
    uart.inherit_settings(ID("copy"), ID("pins"))
    with pytest.raises(cv.Invalid, match="requires baud rate 115200") as err:
        _device(baud_rate=115200)
    assert err.value.path[-3:] == ["uart", 0, CONF_BAUD_RATE]
    assert "(via copy)" in str(err.value)


def test_device_without_settings_needs_no_source(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config())
    _device()


def test_without_a_source_the_uart_needs_its_own_settings(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config())
    with pytest.raises(cv.Invalid, match="required key not provided"):
        _device(baud_rate=9600)


def test_inherited_settings_are_applied_from_the_source(
    set_core_config: SetCoreConfigCallable, monkeypatch: pytest.MonkeyPatch
) -> None:
    full = _full_config()
    full["uart"][0][CONF_PARITY] = cv.enum(uart.UART_PARITY_OPTIONS, upper=True)("EVEN")
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    monkeypatch.setattr(CORE, "config", full)
    uart.inherit_settings(ID("copy"), ID("pins"))
    uart.apply_inherited_settings(cg.MockObj("link", "->"), ID("copy"))
    assert [str(statement) for statement in CORE.main_statements] == [
        "link->set_baud_rate(9600);",
        "link->set_data_bits(8);",
        "link->set_stop_bits(1);",
        "link->set_parity(uart::UART_CONFIG_PARITY_EVEN);",
    ]


def test_inherited_settings_need_a_registered_source(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config())
    with pytest.raises(ValueError, match="inherit_settings\\(\\) was not called"):
        uart.apply_inherited_settings(cg.MockObj("link", "->"), ID("copy"))


@pytest.mark.parametrize(
    ("data_bits", "parity", "stop_bits", "expected_ms"),
    [
        pytest.param(8, "NONE", 1, 533.333, id="8N1"),
        pytest.param(8, "EVEN", 1, 586.667, id="8E1"),
        pytest.param(7, "EVEN", 1, 533.333, id="7E1"),
        pytest.param(8, "NONE", 2, 586.667, id="8N2"),
        pytest.param(8, "EVEN", 2, 640.0, id="8E2"),
        pytest.param(7, "ODD", 2, 586.667, id="7O2"),
    ],
)
def test_wire_time_counts_every_bit_of_the_framing(
    set_core_config: SetCoreConfigCallable,
    monkeypatch: pytest.MonkeyPatch,
    data_bits: int,
    parity: str,
    stop_bits: int,
    expected_ms: float,
) -> None:
    full = _full_config()
    full["uart"][0][CONF_DATA_BITS] = data_bits
    full["uart"][0][CONF_PARITY] = cv.enum(uart.UART_PARITY_OPTIONS, upper=True)(parity)
    full["uart"][0][CONF_STOP_BITS] = stop_bits
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    monkeypatch.setattr(CORE, "config", full)
    # 512 bytes at 9600 baud
    assert uart.wire_time_ms(ID("pins"), 512) == pytest.approx(expected_ms, abs=0.001)


def test_wire_time_uses_the_settings_of_the_source(
    set_core_config: SetCoreConfigCallable, monkeypatch: pytest.MonkeyPatch
) -> None:
    full = _full_config()
    full["uart"][0][CONF_PARITY] = cv.enum(uart.UART_PARITY_OPTIONS, upper=True)("EVEN")
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    monkeypatch.setattr(CORE, "config", full)
    uart.inherit_settings(ID("copy"), ID("pins"))
    assert uart.wire_time_ms(ID("copy"), 512) == pytest.approx(586.667, abs=0.001)


def test_wire_time_without_a_baud_rate_is_none(
    set_core_config: SetCoreConfigCallable, monkeypatch: pytest.MonkeyPatch
) -> None:
    full = _full_config()
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    monkeypatch.setattr(CORE, "config", full)
    assert uart.wire_time_ms(ID("copy"), 512) is None
