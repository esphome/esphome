"""Tests for the time bytes take on the serial line behind a UART, if it has one."""

import pytest

from esphome.components import tcp_uart, uart, virtual_uart
from esphome.config import Config
from esphome.const import CONF_BAUD_RATE, CONF_ID, PlatformFramework
from esphome.core import CORE, ID
from tests.component_tests.types import SetCoreConfigCallable

# 512 bytes of 8N1 at 9600 baud
LINE_MS = 533.333


@pytest.fixture
def full_config(
    set_core_config: SetCoreConfigCallable, monkeypatch: pytest.MonkeyPatch
) -> Config:
    """A hardware UART, a usb_uart channel, an ESP JTAG channel, a tcp_uart and a virtual_uart, all at 9600 baud."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data={"variant": "ESP32S3"})
    # Its schema is built on import and needs the target.
    from esphome.components import usb_uart

    full = Config()
    full["uart"] = [{CONF_ID: ID("pins"), CONF_BAUD_RATE: 9600}]
    full["usb_uart"] = [
        usb_uart.channel_schema(usb_uart._TYPES_BY_NAME[type_])(
            {"channels": [{CONF_ID: channel_id, CONF_BAUD_RATE: 9600}]}
        )
        for type_, channel_id in (("CH34X", "usb"), ("ESP_JTAG", "jtag"))
    ]
    full["tcp_uart"] = [
        tcp_uart.CONFIG_SCHEMA({CONF_ID: "tcp", "role": "server", "port": 6638})
    ]
    full["virtual_uart"] = [
        virtual_uart.CONFIG_SCHEMA({CONF_ID: "bridged", CONF_BAUD_RATE: 9600})
    ]
    full["forwarder"] = [{CONF_ID: ID("copy")}]
    full.declare_ids += [
        (full["uart"][0][CONF_ID], ["uart", 0, CONF_ID]),
        (
            full["usb_uart"][0]["channels"][0][CONF_ID],
            ["usb_uart", 0, "channels", 0, CONF_ID],
        ),
        (
            full["usb_uart"][1]["channels"][0][CONF_ID],
            ["usb_uart", 1, "channels", 0, CONF_ID],
        ),
        (full["tcp_uart"][0][CONF_ID], ["tcp_uart", 0, CONF_ID]),
        (full["virtual_uart"][0][CONF_ID], ["virtual_uart", 0, CONF_ID]),
        (full["forwarder"][0][CONF_ID], ["forwarder", 0, CONF_ID]),
    ]
    monkeypatch.setattr(CORE, "config", full)
    return full


@pytest.mark.parametrize("uart_id", ["pins", "usb"])
@pytest.mark.usefixtures("full_config")
def test_a_serial_line_takes_its_wire_time(uart_id: str) -> None:
    assert uart.line_time_ms(ID(uart_id), 512) == pytest.approx(LINE_MS, abs=0.001)
    assert uart.line_time_ms(ID(uart_id), 512) == uart.wire_time_ms(ID(uart_id), 512)


@pytest.mark.parametrize("uart_id", ["tcp", "bridged", "jtag"])
@pytest.mark.usefixtures("full_config")
def test_an_unclocked_uart_without_a_line_has_none(uart_id: str) -> None:
    assert uart.wire_time_ms(ID(uart_id), 512) is not None
    assert uart.line_time_ms(ID(uart_id), 512) is None


@pytest.mark.parametrize(
    ("source", "expected_ms"),
    [
        pytest.param("pins", LINE_MS, id="hardware"),
        pytest.param("usb", LINE_MS, id="usb_uart"),
        pytest.param("tcp", None, id="tcp_uart"),
    ],
)
@pytest.mark.usefixtures("full_config")
def test_an_unmarked_uart_follows_its_settings_source(
    source: str, expected_ms: float | None
) -> None:
    uart.inherit_settings(ID("copy"), ID(source))
    assert uart.line_time_ms(ID("copy"), 512) == pytest.approx(expected_ms, abs=0.001)


@pytest.mark.usefixtures("full_config")
def test_a_marked_uart_is_judged_by_itself() -> None:
    uart.inherit_settings(ID("bridged"), ID("pins"))
    assert uart.line_time_ms(ID("bridged"), 512) is None


@pytest.mark.usefixtures("full_config")
def test_a_marked_uart_in_the_middle_of_the_chain_decides() -> None:
    uart.inherit_settings(ID("bridged"), ID("pins"))
    uart.inherit_settings(ID("copy"), ID("bridged"))
    assert uart.line_time_ms(ID("copy"), 512) is None
