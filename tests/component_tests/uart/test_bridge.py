"""Tests for the bridge uart platform's final validation and code generation."""

from collections.abc import Callable
from pathlib import Path
from unittest import mock

import pytest

from esphome import config_validation as cv
from esphome.components import uart
from esphome.components.bridge import DOMAIN as BRIDGE_DOMAIN
from esphome.components.uart import bridge
from esphome.components.uart.bridge import CONF_PEER_ID
from esphome.config import Config, read_config
from esphome.const import CONF_ID, CONF_PLATFORM, CONF_UART_ID, PlatformFramework
from esphome.core import CORE, ID
from esphome.types import ConfigType
from tests.component_tests.helpers import uart_full_config
from tests.component_tests.types import SetCoreConfigCallable

_final_validate = bridge._final_validate
_THREE_UARTS = [{CONF_ID: ID(f"uart_{index}")} for index in range(3)]


def _bridge_config(uart_id: str, peer_id: str) -> ConfigType:
    return {CONF_UART_ID: ID(uart_id), CONF_PEER_ID: ID(peer_id)}


def _set_config(set_core_config: SetCoreConfigCallable, full: Config) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)


def test_accepts_two_free_uarts(set_core_config: SetCoreConfigCallable) -> None:
    _set_config(set_core_config, uart_full_config(_THREE_UARTS))
    _final_validate(_bridge_config("uart_0", "uart_1"))


def test_rejects_the_same_uart_on_both_ends(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_config(set_core_config, uart_full_config(_THREE_UARTS))
    with pytest.raises(cv.Invalid, match="same UART"):
        _final_validate(_bridge_config("uart_0", "uart_0"))


def test_rejects_a_uart_in_two_bridges_under_either_key(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_config(set_core_config, uart_full_config(_THREE_UARTS))
    _final_validate(_bridge_config("uart_0", "uart_1"))
    with pytest.raises(cv.Invalid, match="already used by another 'bridge' entry"):
        _final_validate(_bridge_config("uart_2", "uart_0"))


@pytest.mark.parametrize("key", [CONF_UART_ID, CONF_PEER_ID])
def test_rejects_a_uart_that_serves_several_clients(
    set_core_config: SetCoreConfigCallable, key: str
) -> None:
    _set_config(set_core_config, uart_full_config(_THREE_UARTS[:2]))
    uart.mark_multi_client(ID("uart_1"))
    ids = {
        key: "uart_1",
        CONF_PEER_ID if key == CONF_UART_ID else CONF_UART_ID: "uart_0",
    }
    config = _bridge_config(ids[CONF_UART_ID], ids[CONF_PEER_ID])
    with pytest.raises(cv.Invalid, match="serve one client") as err:
        _final_validate(config)
    assert err.value.path == [key]


@pytest.mark.parametrize("hops", [1, 2])
def test_rejects_a_uart_that_passes_on_one_that_serves_several_clients(
    set_core_config: SetCoreConfigCallable, hops: int
) -> None:
    _set_config(set_core_config, uart_full_config(_THREE_UARTS))
    uart.mark_multi_client(ID("tcp_line"))
    # As uart_split does for its outputs.
    uart.inherit_settings(ID("uart_2"), ID("tcp_line"))
    uart.inherit_settings(ID("uart_1"), ID("uart_2") if hops == 2 else ID("tcp_line"))
    with pytest.raises(cv.Invalid, match="serve one client") as err:
        _final_validate(_bridge_config("uart_0", "uart_1"))
    assert err.value.path == [CONF_PEER_ID]


@pytest.mark.parametrize("router", ["uart_1", "uart_2"])
def test_accepts_a_uart_that_routes_the_replies_of_one_that_serves_several_clients(
    set_core_config: SetCoreConfigCallable, router: str
) -> None:
    _set_config(set_core_config, uart_full_config(_THREE_UARTS))
    uart.mark_multi_client(ID("tcp_line"))
    # As a Modbus TCP gateway does: it sends each reply to the client that asked.
    uart.inherit_settings(
        ID("uart_2"), ID("tcp_line"), routes_replies=router == "uart_2"
    )
    uart.inherit_settings(ID("uart_1"), ID("uart_2"), routes_replies=router == "uart_1")
    _final_validate(_bridge_config("uart_0", "uart_1"))


_CDC_ACM_YAML = """
esphome:
  name: test
esp32:
  variant: esp32s3
  framework:
    type: esp-idf
tinyusb:
usb_cdc_acm:
  interfaces:
    - id: cdc_0
uart:
  - id: uart_0
    tx_pin: 4
    rx_pin: 5
    baud_rate: 9600
  - id: uart_1
    tx_pin: 6
    rx_pin: 7
    baud_rate: 9600
bridge:
"""
# The uart platform takes the CDC-ACM instance as a UART, cdc_acm_uart as its USB end.
_UART_ENTRY = """
  - platform: uart
    uart_id: cdc_0
    peer_id: uart_0
"""
_CDC_ACM_ENTRY = """
  - platform: cdc_acm_uart
    uart_id: uart_1
    usb_cdc_acm_id: cdc_0
"""


@pytest.mark.parametrize(
    "entries",
    [_UART_ENTRY + _CDC_ACM_ENTRY, _CDC_ACM_ENTRY + _UART_ENTRY],
    ids=["uart_first", "cdc_acm_uart_first"],
)
def test_rejects_a_cdc_acm_interface_in_bridges_of_both_platforms(
    entries: str, tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(_CDC_ACM_YAML + entries)
    assert read_config({}) is None
    assert "'cdc_0' is already used by another 'bridge'" in capsys.readouterr().out


@pytest.mark.parametrize(
    ("uart_id", "threshold"),
    [
        # Unset on a bridge end: the largest batch, so few frames end on one.
        ("bridged_default", uart.MAX_RX_FULL_THRESHOLD),
        # Set by the user: kept.
        ("bridged_set", 20),
        # Not a bridge end: about 10 ms at 9600 baud.
        ("not_bridged", 8),
    ],
)
def test_a_bridge_end_gets_the_largest_rx_full_threshold_unless_set(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    uart_id: str,
    threshold: int,
) -> None:
    main_cpp = generate_main(component_config_path("bridge_rx_full_threshold.yaml"))
    assert f"{uart_id}->set_rx_full_threshold({threshold});" in main_cpp


def test_a_bridge_end_without_rx_timeout_keeps_the_default_threshold(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    # Without the RX timeout a short frame leaves the FIFO only once the threshold is reached.
    main_cpp = generate_main(component_config_path("bridge_rx_timeout_zero.yaml"))
    assert "no_rx_timeout->set_rx_full_threshold(8);" in main_cpp
    assert (
        f"with_rx_timeout->set_rx_full_threshold({uart.MAX_RX_FULL_THRESHOLD});"
        in main_cpp
    )


_HARDWARE = uart.IDFUARTComponent
_HOST = uart.HostUartComponent
_VIRTUAL = uart.uart_ns.class_("TestVirtualUart", uart.VirtualUARTComponent)
# Any other UART, e.g. a channel of a UART expander.
_OTHER = uart.uart_ns.class_("TestOtherUart", uart.UARTComponent)
# A UART that marks its id with uart.mark_unclocked(), e.g. tcp_uart or a usb_uart channel.
_UNCLOCKED = uart.uart_ns.class_("TestUnclockedUart", uart.UARTComponent)
# Virtual UARTs that pass on the bytes of another UART as they arrive (uart.inherit_settings()):
# of a line, and of an unclocked UART.
_COPY_OF_LINE = uart.uart_ns.class_("TestLineCopy", uart.VirtualUARTComponent)
_COPY_OF_UNCLOCKED = uart.uart_ns.class_("TestUnclockedCopy", uart.VirtualUARTComponent)


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("a_type", "b_type", "expected"),
    [
        (_HARDWARE, _HARDWARE, [("set_wire", 0), ("set_wire", 1)]),
        (_VIRTUAL, _HARDWARE, [("set_virtual", 0), ("set_wire", 1)]),
        (_HARDWARE, _VIRTUAL, [("set_wire", 0), ("set_virtual", 1)]),
        (_VIRTUAL, _VIRTUAL, [("set_virtual", 0), ("set_virtual", 1)]),
        (_HOST, _OTHER, [("set_wire", 0), ("set_wire", 1)]),
        (_OTHER, _VIRTUAL, [("set_wire", 0), ("set_virtual", 1)]),
        (_UNCLOCKED, _HARDWARE, [("set_wire", 1)]),
        (_OTHER, _UNCLOCKED, [("set_wire", 0)]),
        (_UNCLOCKED, _VIRTUAL, [("set_virtual", 1)]),
        # Read like the UART they copy, not handed over block by block.
        (_COPY_OF_LINE, _HARDWARE, [("set_wire", 0), ("set_wire", 1)]),
        (_HARDWARE, _COPY_OF_UNCLOCKED, [("set_wire", 0)]),
    ],
)
async def test_to_code_tells_the_bridge_what_each_end_is(
    a_type: object, b_type: object, expected: list[tuple[str, int]]
) -> None:
    var, add_define, _ = await _run_to_code(a_type, b_type)
    assert [(call[0], call[1][0]) for call in var.method_calls] == expected
    # The sink members are compiled in only for a pushed end.
    pushed = any(name == "set_virtual" for name, _ in expected)
    defines = {call.args for call in add_define.call_args_list}
    assert defines == ({("USE_UART_RX_SINK",)} if pushed else set())


_BUFFER = "uart__link_buffer__pstorage"
_BUFFER_2 = "uart__link_buffer_2__pstorage"


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("a_type", "b_type", "buffers"),
    [
        (_HARDWARE, _HARDWARE, [_BUFFER, _BUFFER_2]),
        # The pipe from the virtual end reads its pushed blocks into a buffer while the line is busy.
        (_VIRTUAL, _HARDWARE, [_BUFFER, _BUFFER_2]),
        (_VIRTUAL, _VIRTUAL, ["nullptr", "nullptr"]),
        # A copy of a line is polled, so the pipe from it needs a buffer.
        (_COPY_OF_LINE, _VIRTUAL, [_BUFFER, _BUFFER_2]),
    ],
)
async def test_to_code_gives_a_block_buffer_only_to_a_pipe_that_uses_it(
    a_type: object, b_type: object, buffers: list[str]
) -> None:
    _, _, new_component = await _run_to_code(a_type, b_type)
    assert [str(arg) for arg in new_component.call_args.args[3:]] == buffers
    statements = [str(statement) for statement in CORE.global_statements]
    assert statements == [
        f"static uint8_t {name}[uart::UARTBridgePipe::BLOCK_SIZE];"
        for name in buffers
        if name != "nullptr"
    ]


async def _run_to_code(
    a_type: object, b_type: object
) -> tuple[mock.MagicMock, mock.MagicMock, mock.AsyncMock]:
    ends = {
        "end_a": ID("end_a", is_declaration=True, type=a_type),
        "end_b": ID("end_b", is_declaration=True, type=b_type),
    }
    for end in ends.values():
        if end.type is _UNCLOCKED:
            uart.mark_unclocked(end)
        if end.type is _COPY_OF_LINE:
            uart.inherit_settings(end, ID("line"))
        if end.type is _COPY_OF_UNCLOCKED:
            uart.inherit_settings(end, uart.mark_unclocked(ID("tcp_line")))

    async def full_id(id_: ID) -> tuple[ID, mock.MagicMock]:
        return ends[id_.id], mock.MagicMock(name=id_.id)

    var = mock.MagicMock()
    with (
        mock.patch.object(bridge.cg, "get_variable_with_full_id", side_effect=full_id),
        mock.patch.object(
            bridge.cg, "new_component", new_callable=mock.AsyncMock, return_value=var
        ) as new_component,
        mock.patch.object(bridge.cg, "add"),
        mock.patch.object(bridge.cg, "add_define") as add_define,
    ):
        await bridge.to_code(
            {
                CONF_ID: ID("link", is_declaration=True, type=bridge.UARTBridge),
                CONF_UART_ID: ID("end_a"),
                CONF_PEER_ID: ID("end_b"),
            }
        )
    return var, add_define, new_component


def _uart_bridge(uart_id: str, peer_id: str) -> ConfigType:
    return {CONF_PLATFORM: "uart", **_bridge_config(uart_id, peer_id)}


@pytest.mark.parametrize(
    ("full", "expected"),
    [
        pytest.param(
            {BRIDGE_DOMAIN: [_uart_bridge("tcp_link", "rs485")]},
            ["rs485"],
            id="link_as_uart_id",
        ),
        pytest.param(
            {BRIDGE_DOMAIN: [_uart_bridge("rs485", "tcp_link")]},
            ["rs485"],
            id="link_as_peer_id",
        ),
        pytest.param(
            {
                BRIDGE_DOMAIN: [
                    _uart_bridge("rs485", "tcp_link"),
                    _uart_bridge("tcp_link", "rs232"),
                    _uart_bridge("uart_0", "uart_1"),
                ]
            },
            ["rs485", "rs232"],
            id="several_bridges",
        ),
        pytest.param(
            {
                BRIDGE_DOMAIN: [
                    {CONF_PLATFORM: "other", **_bridge_config("tcp_link", "rs485")}
                ]
            },
            [],
            id="other_platform_ignored",
        ),
        pytest.param({}, [], id="no_bridge"),
    ],
)
@pytest.mark.parametrize(
    "link", [pytest.param(ID("tcp_link"), id="id"), pytest.param("tcp_link", id="str")]
)
def test_bridged_peers(full: ConfigType, expected: list[str], link: ID | str) -> None:
    assert [str(peer) for peer in bridge.bridged_peers(full, link)] == expected
