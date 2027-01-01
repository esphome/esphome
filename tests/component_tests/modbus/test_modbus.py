"""Tests for modbus configuration validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import modbus
from esphome.components.const import CONF_ROLE
from esphome.components.modbus import (
    _HUB_TIME_PERIOD,
    CONF_MODBUS_ID,
    _validate_response_address,
    _validate_server_address,
)
from esphome.const import CONF_ADDRESS, CONF_ID, CONF_UART_ID, PlatformFramework
from esphome.core import ID, TimePeriod
from esphome.types import ConfigType
from tests.component_tests.helpers import uart_full_config
from tests.component_tests.types import SetCoreConfigCallable


def test_server_address_accepts_valid_unit_address() -> None:
    # A normal unit address (1-247) is accepted and returned as an int.
    assert _validate_server_address(1) == 1
    assert _validate_server_address(247) == 247


def test_server_address_accepts_hex_string() -> None:
    # hex_uint8_t parses hex strings, and the validator returns the parsed int.
    assert _validate_server_address("0x10") == 0x10


def test_server_address_zero_rejected() -> None:
    # Address 0 is the Modbus broadcast address and cannot identify a server device.
    with pytest.raises(cv.Invalid, match="broadcast address"):
        _validate_server_address(0)


def test_response_address_zero_says_a_broadcast_is_never_answered() -> None:
    # modbus.send_response cannot answer address 0: nobody answers a broadcast.
    with pytest.raises(cv.Invalid, match="A broadcast is never answered"):
        _validate_response_address(0)
    assert _validate_response_address(5) == 5


def test_server_schema_rejects_address_zero() -> None:
    # The server-role schema wires in _validate_server_address, so address 0 is rejected there too.
    schema = modbus.modbus_device_schema(0x01, role="server")
    with pytest.raises(cv.Invalid, match="broadcast address"):
        schema({CONF_MODBUS_ID: "hub", CONF_ADDRESS: 0})


def test_client_schema_still_accepts_address_zero() -> None:
    # A client may address 0: writes are broadcast, and reads are allowed with allow_broadcast_read.
    schema = modbus.modbus_device_schema(0x01)
    assert schema({CONF_MODBUS_ID: "hub", CONF_ADDRESS: 0})[CONF_ADDRESS] == 0


def test_hub_time_accepts_up_to_65535_ms() -> None:
    assert _HUB_TIME_PERIOD("65535ms").total_milliseconds == 65535


def test_hub_time_rejects_values_the_hub_would_truncate() -> None:
    # The setters take 16-bit milliseconds: 70 s would silently become 4464 ms.
    with pytest.raises(cv.Invalid):
        _HUB_TIME_PERIOD("70s")


def _hub(hub_id: str, uart_id: str, role: str, **extra: object) -> ConfigType:
    return {CONF_ID: ID(hub_id), CONF_UART_ID: ID(uart_id), CONF_ROLE: role, **extra}


def _client_hub(hub_id: str, uart_id: str, wait_ms: int) -> ConfigType:
    return _hub(
        hub_id,
        uart_id,
        "client",
        send_wait_time=TimePeriod(milliseconds=wait_ms),
        turnaround_time=TimePeriod(milliseconds=600),
    )


def test_hub_roles_are_those_on_the_uart() -> None:
    full = {"modbus": [_hub("a", "bus", "server"), _hub("b", "other", "client")]}
    assert modbus.hub_roles(full, "bus") == ["server"]
    assert modbus.hub_roles(full, "none") == []


def test_server_addresses_come_from_server_device_validation(
    set_core_config: SetCoreConfigCallable,
) -> None:
    hubs = [_hub("hub", "bus", "server"), _hub("other", "pins", "server")]
    full_config = uart_full_config(
        [{CONF_ID: ID("bus")}, {CONF_ID: ID("pins")}], modbus=hubs
    )
    for index, hub in enumerate(hubs):
        full_config.declare_ids.append((hub[CONF_ID], ["modbus", index, CONF_ID]))
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full_config)
    validate = modbus.final_validate_modbus_device("modbus_server", role="server")
    for hub, address in (("hub", 255), ("hub", 1), ("other", 2), ("hub", 1)):
        validate({CONF_MODBUS_ID: ID(hub), CONF_ADDRESS: address})
    full = {"modbus": hubs}
    assert modbus.server_addresses(full, "bus") == [1, 255]
    assert modbus.server_addresses(full, "pins") == [2]
    assert modbus.server_addresses(full, "none") == []


def test_longest_client_wait_skips_the_given_uarts() -> None:
    full = {
        "modbus": [
            _client_hub("slow", "tcp", 5000),
            _client_hub("rtu", "pins", 2000),
            _hub("server", "inbound", "server"),
        ]
    }
    assert modbus.longest_client_wait_ms(full, set()) == 5600
    assert modbus.longest_client_wait_ms(full, {"tcp"}) == 2600
    assert modbus.longest_client_wait_ms(full, {"tcp", "pins"}) == 0


@pytest.mark.parametrize(
    ("hub_uart", "wire_ms", "expected", "calls"),
    [
        pytest.param("link", 266.7, 267, [("link", 256)], id="hub-on-the-uart"),
        pytest.param("other", 266.7, 0, [], id="no-hub-on-the-uart"),
        pytest.param("link", None, 0, [("link", 256)], id="no-baud-rate"),
    ],
)
def test_longest_frame_time(
    monkeypatch: pytest.MonkeyPatch,
    hub_uart: str,
    wire_ms: float | None,
    expected: int,
    calls: list[tuple[str, int]],
) -> None:
    seen: list[tuple[str, int]] = []

    def wire_time_ms(uart_id: ID, byte_count: int) -> float | None:
        seen.append((str(uart_id), byte_count))
        return wire_ms

    monkeypatch.setattr(modbus.uart, "wire_time_ms", wire_time_ms)
    full = {"modbus": [_hub("hub", hub_uart, "server")]}
    assert modbus.longest_frame_time_ms(full, ID("link")) == expected
    assert seen == calls
