import esphome.codegen as cg
from esphome.components import uart
from esphome.components.bridge import DOMAIN as BRIDGE_DOMAIN
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PLATFORM, CONF_UART_ID
from esphome.core import ID
from esphome.types import ConfigType

from .. import _settings_source, uart_ns

CODEOWNERS = ["@Bascht74"]
DEPENDENCIES = ["uart"]

CONF_PEER_ID = "peer_id"

# How long the bridge waits after the last chunk from a UART that hands over bytes in chunks (TCP, USB) before it sends
# them on. Keep in sync with CHUNKED_FRAME_GAP_US in uart_bridge.cpp.
CHUNKED_FRAME_GAP_MS = 50

UARTBridge = uart_ns.class_("UARTBridge", cg.Component)
UARTBridgePipe = uart_ns.class_("UARTBridgePipe")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(UARTBridge),
        cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
        cv.Required(CONF_PEER_ID): cv.use_id(uart.UARTComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


def _final_validate(config: ConfigType) -> None:
    if str(config[CONF_UART_ID]) == str(config[CONF_PEER_ID]):
        raise cv.Invalid("The two ends are the same UART.", [CONF_PEER_ID])
    for key in (CONF_UART_ID, CONF_PEER_ID):
        uart.claim_exclusive(config, BRIDGE_DOMAIN, key)
        # A frame that ends right on a full driver batch comes without an RX timeout, so the bridge waits for its
        # longer batch gap and joins it to the next frame. The largest batch makes that rare.
        uart.request_rx_full_threshold(config[key], uart.MAX_RX_FULL_THRESHOLD)
        # The bridge does not read the protocol, so a reply could go to another client than the one that asked.
        if uart.is_multi_client(config[key]):
            raise cv.Invalid(
                "A bridge cannot tell which client a reply is for; set this UART to serve one client.",
                [key],
            )


FINAL_VALIDATE_SCHEMA = _final_validate


def bridged_peers(full: ConfigType, uart_id: ID) -> list[ID]:
    """The UARTs that a uart bridge in the full config connects to uart_id."""
    name = str(uart_id)
    return [
        bridge[other]
        for bridge in full.get(BRIDGE_DOMAIN) or []
        if bridge.get(CONF_PLATFORM) == "uart"
        for key, other in ((CONF_UART_ID, CONF_PEER_ID), (CONF_PEER_ID, CONF_UART_ID))
        if str(bridge[key]) == name
    ]


async def to_code(config: ConfigType) -> None:
    ends = [
        await cg.get_variable_with_full_id(config[CONF_UART_ID]),
        await cg.get_variable_with_full_id(config[CONF_PEER_ID]),
    ]
    # A copy of another UART (uart.inherit_settings()) is read like that UART, not pushed.
    sources = [_settings_source(end_id) for end_id, _ in ends]
    pushed = [
        source is None and end_id.type.inherits_from(uart.VirtualUARTComponent)
        for (end_id, _), source in zip(ends, sources, strict=True)
    ]
    # The pipe from end i to end i ^ 1 writes a pushed block straight to a virtual destination, without a buffer.
    buffers = [
        cg.nullptr
        if pushed[end] and pushed[end ^ 1]
        else cg.static_buffer(
            config[CONF_ID], cg.uint8, f"{UARTBridgePipe}::BLOCK_SIZE"
        )
        for end in range(2)
    ]
    var = await cg.new_component(config, ends[0][1], ends[1][1], *buffers)
    for end, (end_id, end_var) in enumerate(ends):
        if pushed[end]:
            cg.add_define("USE_UART_RX_SINK")
            cg.add(var.set_virtual(end, end_var))
        elif not uart.is_unclocked(sources[end] or end_id):
            cg.add(var.set_wire(end))
