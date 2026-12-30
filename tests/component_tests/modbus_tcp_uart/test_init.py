"""Tests for the modbus_tcp_uart schema and code generation."""

from collections.abc import Callable
from contextlib import nullcontext
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components import modbus_tcp_uart, uart
from esphome.components.const import CONF_ROLE
from esphome.components.tcp_uart import CONF_TCP_UART_ID
from esphome.components.uart.bridge import CONF_PEER_ID
from esphome.const import CONF_ID, CONF_UART_ID, PlatformFramework
from esphome.core import ID, TimePeriod
from esphome.types import ConfigType
from tests.component_tests.helpers import uart_full_config
from tests.component_tests.types import SetCoreConfigCallable


def test_devices_are_checked_against_the_tcp_uart_settings() -> None:
    config = modbus_tcp_uart.CONFIG_SCHEMA(
        {CONF_ID: "adapter", CONF_TCP_UART_ID: "link"}
    )
    # A device such as senseair on the adapter is checked against the settings of the tcp_uart.
    assert str(uart._settings_source(config[CONF_ID])) == "link"


def _set(set_core_config: SetCoreConfigCallable, **domains: list[ConfigType]) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config=uart_full_config([{CONF_ID: ID("link")}], **domains),
    )


def _adapter(adapter_id: str, role: str = "client") -> ConfigType:
    return {CONF_ID: ID(adapter_id), CONF_TCP_UART_ID: ID("link"), CONF_ROLE: role}


def _hub(hub_id: str, uart_id: str, role: str, **extra: object) -> ConfigType:
    return {CONF_ID: ID(hub_id), CONF_UART_ID: ID(uart_id), CONF_ROLE: role, **extra}


def test_a_second_adapter_on_one_link_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set(set_core_config)
    modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first"))
    with pytest.raises(cv.Invalid, match="already used by another 'modbus_tcp_uart'"):
        modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("second"))


@pytest.mark.parametrize(
    ("domain", "entry"),
    [
        ("senseair", {CONF_UART_ID: ID("link")}),
        # A bridge can name the link as either end.
        ("bridge", {CONF_UART_ID: ID("pins"), CONF_PEER_ID: ID("link")}),
    ],
)
def test_a_device_reading_the_link_directly_is_rejected(
    set_core_config: SetCoreConfigCallable, domain: str, entry: ConfigType
) -> None:
    _set(set_core_config, **{domain: [entry]})
    with pytest.raises(cv.Invalid, match=f"also used by '{domain}'"):
        modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first"))


def test_a_sensor_that_only_names_the_link_is_allowed(
    set_core_config: SetCoreConfigCallable,
) -> None:
    # The tcp_uart sensors read the connection state, not the bytes.
    _set(set_core_config, sensor=[{CONF_TCP_UART_ID: ID("link"), CONF_ID: ID("s")}])
    modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first"))


@pytest.mark.parametrize(
    ("link_role", "hub_role", "hub_uart", "error"),
    [
        ("client", "server", "mb_link", "role: client"),
        ("client", "client", "mb_link", None),
        ("server", "server", "mb_link", None),
        ("server", "client", "mb_link", "role: server"),
        # A hub on another UART is not checked.
        ("client", "server", "pins", None),
    ],
)
def test_the_hub_on_the_link_uses_the_link_role(
    set_core_config: SetCoreConfigCallable,
    link_role: str,
    hub_role: str,
    hub_uart: str,
    error: str | None,
) -> None:
    _set(set_core_config, modbus=[_hub("hub", hub_uart, hub_role)])
    config = {
        CONF_ID: ID("mb_link", is_declaration=True),
        CONF_TCP_UART_ID: ID("link"),
        CONF_ROLE: link_role,
    }
    with nullcontext() if error is None else pytest.raises(cv.Invalid, match=error):
        modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(config)


@pytest.mark.parametrize(
    ("link_role", "connections", "error"),
    [
        ("client", 1, None),
        ("client", 2, "one connection"),
        ("server", 2, None),
    ],
)
def test_a_client_link_needs_a_tcp_uart_with_one_connection(
    set_core_config: SetCoreConfigCallable,
    link_role: str,
    connections: int,
    error: str | None,
) -> None:
    _set(set_core_config)
    if connections > 1:
        uart.mark_multi_client(ID("link"))
    with nullcontext() if error is None else pytest.raises(cv.Invalid, match=error):
        modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first", link_role))


def _client_hub(hub_id: str, uart_id: str) -> ConfigType:
    return _hub(
        hub_id,
        uart_id,
        "client",
        send_wait_time=TimePeriod(seconds=2),
        turnaround_time=TimePeriod(milliseconds=600),
    )


def test_reply_timeout_outlasts_two_transactions_on_a_client_hub() -> None:
    full = {
        "modbus": [_client_hub("rtu", "pins"), _hub("tcp", "inbound", "server")],
    }
    # 1 s for the reply, plus 2 x (0.6 s + 2 s): the transaction ahead and this one
    assert modbus_tcp_uart._reply_timeout_ms(full, ID("inbound")) == 6200
    assert (
        modbus_tcp_uart._reply_timeout_ms(
            {"modbus": [_hub("tcp", "inbound", "server")]}, ID("inbound")
        )
        == 1000
    )


def test_reply_timeout_skips_a_client_hub_on_a_client_link() -> None:
    # That hub only talks Modbus TCP, so no forwarded request waits behind it.
    full = {
        "modbus_tcp_uart": [
            {CONF_ID: ID("outbound"), CONF_ROLE: "client"},
            {CONF_ID: ID("inbound"), CONF_ROLE: "server"},
        ],
        "modbus": [
            _client_hub("tcp_client", "outbound"),
            _hub("tcp", "inbound", "server"),
        ],
    }
    assert modbus_tcp_uart._reply_timeout_ms(full, ID("inbound")) == 1000
    full["modbus"].append(_client_hub("rtu", "pins"))
    assert modbus_tcp_uart._reply_timeout_ms(full, ID("inbound")) == 6200


def test_served_units_are_kept_in_flash(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("served_units.yaml"))

    # On ESP8266 a plain const array would sit in RAM.
    assert re.search(
        r"static constexpr uint8_t modbus_tcp_uart_units\w*\[\] PROGMEM = \{0x05\};",
        main_cpp,
    )
    # 1 s, plus the hub's previous reply of 256 bytes of 10 bits at 9600 baud: 266.7 ms
    assert "set_reply_timeout(1267)" in main_cpp
    assert "set_broadcast_wait" not in main_cpp


@pytest.mark.parametrize(
    ("baud_rate", "timeout_ms"),
    [
        # 1 s, plus 256 bytes of 10 bits: 1066.7 ms at 2400 baud, 26.7 ms at 96000 baud.
        (2400, 2067),
        (96000, 1027),
    ],
)
def test_reply_timeout_waits_for_the_previous_reply_of_the_hub(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
    baud_rate: int,
    timeout_ms: int,
) -> None:
    # The hub holds a reply until its previous one has crossed the link, so a long reply delays the next one.
    config = component_config_path("served_units.yaml").read_text()
    path = tmp_path / "served_units.yaml"
    path.write_text(
        config.replace("port: 1502", f"port: 1502\n    baud_rate: {baud_rate}")
    )
    main_cpp = generate_main(path)

    assert f"set_reply_timeout({timeout_ms})" in main_cpp


def test_a_link_without_a_hub_creates_no_hub(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    # modbus_base gives the link the frame lengths; loading it must not add a default hub on the link.
    main_cpp = generate_main(component_config_path("no_hub.yaml"))

    assert "modbus_tcp_uart::ModbusTcpUart" in main_cpp
    assert "modbus::Modbus" not in main_cpp


def test_a_server_link_with_several_connections_can_be_bridged(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    # The link sends each reply to the client that asked, so a bridge to RS485 may serve several clients.
    main_cpp = generate_main(component_config_path("bridge_several_clients.yaml"))

    assert "uart::UARTBridge" in main_cpp


@pytest.mark.parametrize(
    ("baud_rate", "timeout_ms", "broadcast_ms"),
    [
        # 1 s, plus 2 x 256 bytes of 10 bits: 2133.3 ms at 2400 baud, 533.3 ms at 9600 baud.
        # A broadcast of 256 bytes takes half of that, after the 200 ms turnaround delay and the bridge's 50 ms
        # frame gap.
        (2400, 3134, 1317),
        (9600, 1534, 517),
    ],
)
def test_reply_timeout_waits_for_the_bridged_serial_line(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
    baud_rate: int,
    timeout_ms: int,
    broadcast_ms: int,
) -> None:
    # A slow line behind a bridge: a reply that ends after the timeout would go to the next client.
    config = component_config_path("bridge_several_clients.yaml").read_text()
    path = tmp_path / "bridge.yaml"
    path.write_text(config.replace("baud_rate: 9600", f"baud_rate: {baud_rate}"))
    main_cpp = generate_main(path)

    assert f"set_reply_timeout({timeout_ms})" in main_cpp
    assert f"set_broadcast_wait({broadcast_ms})" in main_cpp


def test_reply_timeout_waits_for_a_serial_line_behind_a_usb_adapter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
) -> None:
    # The bytes cross USB without a serial line's timing, but the adapter still sends them at its baud rate.
    config = component_config_path("bridge_several_clients.yaml").read_text()
    config = config.replace("board: esp32dev", "board: esp32-s3-devkitc-1").replace(
        "uart:\n  - id: rs485\n    tx_pin: 17\n    rx_pin: 16\n    baud_rate: 9600\n",
        "usb_host:\n\nusb_uart:\n  - type: ch34x\n    channels:\n"
        "      - id: rs485\n        baud_rate: 2400\n",
    )
    path = tmp_path / "bridge.yaml"
    path.write_text(config)
    main_cpp = generate_main(path)

    assert "usb_uart::USBUartChannel" in main_cpp
    assert "set_reply_timeout(3134)" in main_cpp
    assert "set_broadcast_wait(1317)" in main_cpp


def test_a_bridge_to_another_tcp_link_adds_no_wire_time(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
) -> None:
    # The client link only has the nominal baud rate of its tcp_uart; nothing paces it as a serial line.
    config = component_config_path("bridge_several_clients.yaml").read_text()
    config = config.replace(
        "modbus_tcp_uart:\n",
        "  - id: outbound\n    host: 192.0.2.10\n    port: 502\n\n"
        "modbus_tcp_uart:\n  - id: outbound_uart\n    tcp_uart_id: outbound\n",
    ).replace("uart_id: rs485", "uart_id: outbound_uart")
    path = tmp_path / "bridge.yaml"
    path.write_text(config)
    main_cpp = generate_main(path)

    assert "set_reply_timeout(1000)" in main_cpp
    assert "set_broadcast_wait" not in main_cpp
