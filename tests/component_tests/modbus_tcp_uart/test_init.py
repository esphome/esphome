"""Tests for the modbus_tcp_uart schema and code generation."""

from collections.abc import Callable
from contextlib import nullcontext
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components import modbus, modbus_tcp_uart, uart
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


def test_a_device_reading_the_link_directly_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set(set_core_config, senseair=[{CONF_UART_ID: ID("link")}])
    with pytest.raises(cv.Invalid, match="also used by 'senseair'"):
        modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first"))


@pytest.mark.parametrize("key", [CONF_UART_ID, CONF_PEER_ID])
def test_a_bridge_on_the_link_is_rejected(
    set_core_config: SetCoreConfigCallable, key: str
) -> None:
    # A bridge claims both its ends, under either key.
    _set(set_core_config)
    uart.claim_exclusive({key: ID("link")}, "bridge", key)
    with pytest.raises(cv.Invalid, match="also used by 'bridge'"):
        modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first"))


@pytest.mark.parametrize("key", [CONF_UART_ID, CONF_PEER_ID])
def test_a_bridge_validated_after_the_link_is_rejected(
    set_core_config: SetCoreConfigCallable, key: str
) -> None:
    _set(set_core_config)
    modbus_tcp_uart.FINAL_VALIDATE_SCHEMA(_adapter("first"))
    with pytest.raises(cv.Invalid, match="also used by 'modbus_tcp_uart'"):
        uart.claim_exclusive({key: ID("link")}, "bridge", key)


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


@pytest.mark.parametrize(
    ("client_hubs", "timeout_ms"),
    [
        pytest.param((), 1000, id="server-hub-only"),
        # 1 s for the reply, plus 2 x (0.6 s + 2 s): the transaction ahead and this one
        pytest.param((("rtu", "pins"),), 6200, id="client-hub"),
        # That hub only talks Modbus TCP, so no forwarded request waits behind it.
        pytest.param((("tcp_client", "outbound"),), 1000, id="client-link-hub"),
        pytest.param(
            (("tcp_client", "outbound"), ("rtu", "pins")), 6200, id="both-hubs"
        ),
    ],
)
def test_reply_timeout_outlasts_two_transactions_on_a_client_hub(
    client_hubs: tuple[tuple[str, str], ...], timeout_ms: int
) -> None:
    full = {
        "modbus_tcp_uart": [
            {CONF_ID: ID("outbound"), CONF_ROLE: "client"},
            {CONF_ID: ID("inbound"), CONF_ROLE: "server"},
        ],
        "modbus": [
            *(_client_hub(hub_id, uart_id) for hub_id, uart_id in client_hubs),
            _hub("tcp", "inbound", "server"),
        ],
    }
    assert modbus_tcp_uart._reply_timeout_ms(full, ID("inbound")) == timeout_ms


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
    assert "set_broadcast_wait(200)" in main_cpp


def _generate_edited(
    generate_main: Callable[[str | Path], str],
    config_path: Path,
    tmp_path: Path,
    replacements: tuple[tuple[str, str], ...],
) -> str:
    config = config_path.read_text(encoding="utf-8")
    for old, new in replacements:
        config = config.replace(old, new)
    path = tmp_path / config_path.name
    path.write_text(config, encoding="utf-8")
    return generate_main(path)


@pytest.mark.parametrize(
    ("baud_rate", "timeout_ms"),
    [
        # 1 s, plus 256 bytes of 10 bits: 1066.7 ms at 2400 baud, 266.7 ms at 9600, 26.7 ms at 96000.
        (2400, 2067),
        (9600, 1267),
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
    main_cpp = _generate_edited(
        generate_main,
        component_config_path("served_units.yaml"),
        tmp_path,
        (("port: 1502", f"port: 1502\n    baud_rate: {baud_rate}"),),
    )

    assert f"set_reply_timeout({timeout_ms})" in main_cpp


def test_reply_timeout_adds_the_send_pacing_of_the_hub(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    # The modbus hub owns its pacing rule; the link only adds it to the reply timeout.
    seen: list[str] = []

    def longest_frame_time_ms(full: ConfigType, uart_id: ID) -> int:
        seen.append(str(uart_id))
        return 123

    monkeypatch.setattr(modbus, "longest_frame_time_ms", longest_frame_time_ms)
    main_cpp = generate_main(component_config_path("served_units.yaml"))

    assert "set_reply_timeout(1123)" in main_cpp
    assert seen == ["answer"]


def test_a_link_without_a_hub_creates_no_hub(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    # modbus_base gives the link the frame lengths; loading it must not add a default hub on the link.
    main_cpp = generate_main(component_config_path("no_hub.yaml"))

    assert "modbus_tcp_uart::ModbusTcpUart" in main_cpp
    assert "modbus::Modbus" not in main_cpp


@pytest.mark.parametrize(
    ("replacements", "classes", "timeout_ms", "broadcast_waits"),
    [
        # 1 s, plus 2 x 256 bytes of 10 bits: 2133.3 ms at 2400 baud, 533.3 ms at 9600 baud.
        # A broadcast of 256 bytes takes half of that, after the 200 ms turnaround delay and the bridge's 50 ms
        # frame gap.
        pytest.param(
            (("baud_rate: 9600", "baud_rate: 2400"),),
            ("uart::UARTBridge",),
            3134,
            ["1317"],
            id="2400-baud",
        ),
        # The link sends each reply to the client that asked, so a bridge to RS485 may serve several clients.
        pytest.param((), ("uart::UARTBridge",), 1534, ["517"], id="9600-baud"),
        # The bytes cross USB without a serial line's timing, but the adapter still sends them at its baud rate.
        pytest.param(
            (
                ("board: esp32dev", "board: esp32-s3-devkitc-1"),
                (
                    "uart:\n  - id: rs485\n    tx_pin: 17\n    rx_pin: 16\n    baud_rate: 9600\n",
                    (
                        "usb_host:\n\nusb_uart:\n  - type: ch34x\n    channels:\n"
                        "      - id: rs485\n        baud_rate: 2400\n"
                    ),
                ),
            ),
            ("uart::UARTBridge", "usb_uart::USBUartChannel"),
            3134,
            ["1317"],
            id="usb-adapter",
        ),
        # The client link only has the nominal baud rate of its tcp_uart; nothing paces it as a serial line.
        pytest.param(
            (
                (
                    "modbus_tcp_uart:\n",
                    (
                        "  - id: outbound\n    host: 192.0.2.10\n    port: 502\n\n"
                        "modbus_tcp_uart:\n  - id: outbound_uart\n    tcp_uart_id: outbound\n"
                    ),
                ),
                ("uart_id: rs485", "uart_id: outbound_uart"),
            ),
            ("uart::UARTBridge",),
            1000,
            ["200"],
            id="tcp-link",
        ),
        # A virtual UART has no serial line either, whatever its baud rate.
        pytest.param(
            (
                (
                    "uart:\n  - id: rs485\n    tx_pin: 17\n    rx_pin: 16\n    baud_rate: 9600\n",
                    "virtual_uart:\n  - id: rs485\n    baud_rate: 2400\n",
                ),
            ),
            ("uart::UARTBridge", "virtual_uart::VirtualUART"),
            1000,
            ["200"],
            id="virtual-uart",
        ),
    ],
)
def test_reply_timeout_waits_for_the_bridged_serial_line(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
    replacements: tuple[tuple[str, str], ...],
    classes: tuple[str, ...],
    timeout_ms: int,
    broadcast_waits: list[str],
) -> None:
    # A slow line behind a bridge: a reply that ends after the timeout would go to the next client.
    main_cpp = _generate_edited(
        generate_main,
        component_config_path("bridge_several_clients.yaml"),
        tmp_path,
        replacements,
    )

    assert all(cls in main_cpp for cls in classes)
    assert f"set_reply_timeout({timeout_ms})" in main_cpp
    assert re.findall(r"set_broadcast_wait\((\d+)\)", main_cpp) == broadcast_waits
