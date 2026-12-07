import esphome.codegen as cg
from esphome.components import tcp_uart, uart
from esphome.components.bridge import DOMAIN as BRIDGE_DOMAIN
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_UART_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import _settings_source, uart_ns

CODEOWNERS = ["@Bascht74"]
DEPENDENCIES = ["uart"]

CONF_PEER_ID = "peer_id"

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
    full_config = fv.full_config.get()
    for key in (CONF_UART_ID, CONF_PEER_ID):
        uart.claim_exclusive(config, BRIDGE_DOMAIN, key)
        # The bridge does not read the protocol, so a reply could go to another client than the one that asked.
        # A UART that passes on another one's bytes serves the clients of that one.
        if (
            tcp_uart.max_connections(
                full_config, _settings_source(config[key]) or config[key]
            )
            > 1
        ):
            raise cv.Invalid(
                "A bridge cannot tell which tcp_uart client a reply is for; set max_connections to 1.",
                [key],
            )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    ends = [
        await cg.get_variable_with_full_id(config[CONF_UART_ID]),
        await cg.get_variable_with_full_id(config[CONF_PEER_ID]),
    ]
    # A copy of another UART (uart.inherit_settings()) is read like that UART, not pushed.
    pushed = [
        _settings_source(end_id) is None
        and end_id.type.inherits_from(uart.VirtualUARTComponent)
        for end_id, _ in ends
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
        elif not uart.is_unclocked(_settings_source(end_id) or end_id):
            cg.add(var.set_wire(end))
