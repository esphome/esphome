import math

import esphome.codegen as cg
from esphome.components import modbus, tcp_uart, uart
from esphome.components.const import CONF_ROLE
from esphome.components.tcp_uart import CONF_TCP_UART_ID
from esphome.components.uart.bridge import CONF_PEER_ID, bridged_peers
import esphome.config_validation as cv
from esphome.const import CONF_DEBUG, CONF_ID, CONF_UART_ID
from esphome.core import CORE, ID
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["modbus_base"]
CODEOWNERS = ["@Bascht74"]
DEPENDENCIES = ["tcp_uart"]
DOMAIN = "modbus_tcp_uart"
MULTI_CONF = True

DEFAULT_REPLY_TIMEOUT_MS = 1000
# Address, PDU and CRC
MAX_RTU_FRAME_SIZE = modbus.MAX_PDU_SIZE + 3
# A uart bridge sends what it reads from this link after 50 ms of quiet (CHUNKED_FRAME_GAP_US).
BRIDGE_FRAME_GAP_MS = 50
# The wait after a broadcast without a bridged serial line, BROADCAST_TURNAROUND_MS in modbus_tcp_uart.h.
BROADCAST_TURNAROUND_MS = 200

modbus_tcp_uart_ns = cg.esphome_ns.namespace("modbus_tcp_uart")
ModbusTcpUart = modbus_tcp_uart_ns.class_(
    "ModbusTcpUart", uart.VirtualUARTComponent, cg.Component
)


def _inherit_settings(config: ConfigType) -> ConfigType:
    # A device on this link is checked against the tcp_uart's baud rate and framing. The link sends each reply to the
    # connection that asked, so a bridge to it may serve several clients.
    uart.inherit_settings(
        config[CONF_ID], config[CONF_TCP_UART_ID], routes_replies=True
    )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.All(cv.declare_id(ModbusTcpUart), uart.mark_unclocked),
            cv.Required(CONF_TCP_UART_ID): cv.use_id(tcp_uart.TcpUart),
            cv.Optional(CONF_ROLE, default="client"): cv.one_of(
                *modbus.MODBUS_ROLES, lower=True
            ),
            cv.Optional(CONF_DEBUG): uart.maybe_empty_debug,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _inherit_settings,
)


def _final_validate(config: ConfigType) -> None:
    # A second reader would take the other's replies, and the first reader answers for the wrong unit.
    # tcp_uart_id is not scanned: tcp_uart's own sensor platforms name the link by it. A bridge names it by peer_id.
    uart.claim_exclusive(
        config, DOMAIN, CONF_TCP_UART_ID, scan_keys=(CONF_UART_ID, CONF_PEER_ID)
    )
    want = config[CONF_ROLE]
    full = fv.full_config.get()
    if want == "client" and uart.is_multi_client(config[CONF_TCP_UART_ID]):
        raise cv.Invalid(
            "A client link needs a tcp_uart with one connection. With several, "
            "a request would go to the connection that has the turn, not to the "
            "server of its unit, and no connection has the turn before a server "
            "sends its first byte",
            [CONF_ROLE],
        )
    # The hub's write is a request in one role and a reply in the other.
    if any(role != want for role in modbus.hub_roles(full, str(config[CONF_ID]))):
        raise cv.Invalid(
            f"The modbus hub on this link must use role: {want}. A client link "
            "sends the hub's write as a new request. A server link sends it as "
            "the reply, with the request's transaction id",
            [CONF_ROLE],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


def _bridged_wire_ms(full: ConfigType, link_id: ID, byte_count: int) -> int:
    """Time byte_count bytes take on the slowest serial line bridged to this link, 0 without one."""
    # A TCP peer only has a nominal baud rate; a USB adapter's baud rate is that of its serial line.
    network_links = {
        str(link[CONF_ID])
        for domain in (tcp_uart.DOMAIN, DOMAIN)
        for link in full.get(domain) or []
    }
    return math.ceil(
        max(
            (
                uart.wire_time_ms(peer, byte_count) or 0
                for peer in bridged_peers(full, link_id)
                if str(peer) not in network_links
            ),
            default=0,
        )
    )


def _reply_timeout_ms(full: ConfigType, link_id: ID) -> int:
    """Server: room for one transaction ahead of a forwarded request on a client hub, then its own.

    A bridge from this link to a serial line also waits for a whole request and a whole reply on that line.
    """
    # A client hub on a client link only talks Modbus TCP, never on a bridge path.
    tcp_links = {
        str(link[CONF_ID])
        for link in full.get(DOMAIN) or []
        if link[CONF_ROLE] == "client"
    }
    # One second for the reply path, as without a client hub.
    return (
        DEFAULT_REPLY_TIMEOUT_MS
        + 2 * modbus.longest_client_wait_ms(full, tcp_links)
        + _bridged_wire_ms(full, link_id, 2 * MAX_RTU_FRAME_SIZE)
    )


def _local_hub_wire_ms(full: ConfigType, link_id: ID) -> int:
    """Time the longest reply of a hub on this link takes at the link's baud rate, 0 without a hub.

    The hub sends a reply only once the previous one has had that time to cross the link.
    """
    if not modbus.hub_roles(full, str(link_id)):
        return 0
    return math.ceil(uart.wire_time_ms(link_id, MAX_RTU_FRAME_SIZE) or 0)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_TCP_UART_ID])
    server = config[CONF_ROLE] == "server"
    var = await cg.new_component(config, parent, server)
    if debug := config.get(CONF_DEBUG):
        cg.add_global(uart.uart_ns.using)
        await uart.debug_to_code(debug, var)
    if server:
        cg.add(
            var.set_reply_timeout(
                _reply_timeout_ms(CORE.config, config[CONF_ID])
                + _local_hub_wire_ms(CORE.config, config[CONF_ID])
            )
        )
        # The turnaround delay after a broadcast starts once a bridge has sent the whole broadcast.
        if wire_ms := _bridged_wire_ms(
            CORE.config, config[CONF_ID], MAX_RTU_FRAME_SIZE
        ):
            cg.add(
                var.set_broadcast_wait(
                    BROADCAST_TURNAROUND_MS + BRIDGE_FRAME_GAP_MS + wire_ms
                )
            )
        if units := modbus.server_addresses(CORE.config, str(config[CONF_ID])):
            arr = cg.shared_progmem_array(
                "modbus_tcp_uart_units", cg.uint8, cg.ArrayInitializer(*units)
            )
            cg.add(var.set_units(arr, len(units)))
    # The reader takes these in setup(); every cg.add() runs before that.
    uart.apply_inherited_settings(var, config[CONF_ID])
