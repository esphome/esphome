import esphome.codegen as cg
from esphome.components import modbus, tcp_uart, uart
from esphome.components.const import (
    CONF_DATA_BITS,
    CONF_PARITY,
    CONF_ROLE,
    CONF_STOP_BITS,
)
from esphome.components.tcp_uart import CONF_TCP_UART_ID
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_BAUD_RATE,
    CONF_DEBUG,
    CONF_ID,
    CONF_UART_ID,
)
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@Bascht74"]
DEPENDENCIES = ["tcp_uart"]
DOMAIN = "modbus_tcp_uart"
MULTI_CONF = True

DEFAULT_REPLY_TIMEOUT_MS = 1000

modbus_tcp_uart_ns = cg.esphome_ns.namespace("modbus_tcp_uart")
ModbusTcpUart = modbus_tcp_uart_ns.class_(
    "ModbusTcpUart", uart.VirtualUARTComponent, cg.Component
)


def _inherit_settings(config: ConfigType) -> ConfigType:
    # A device on this link is checked against the tcp_uart's baud rate and framing.
    uart.inherit_settings(config[CONF_ID], config[CONF_TCP_UART_ID])
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ModbusTcpUart),
            cv.Required(CONF_TCP_UART_ID): cv.use_id(tcp_uart.TcpUart),
            cv.Optional(CONF_ROLE, default="client"): cv.one_of(
                *modbus.MODBUS_ROLES, lower=True
            ),
            cv.Optional(CONF_DEBUG): uart.maybe_empty_debug,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _inherit_settings,
)


def _claim_link(config: ConfigType) -> None:
    # A second reader would take the other's replies, and the first reader answers for the wrong unit.
    # The scan finds a uart_id naming the link, not a bare id: action or a lambda.
    # Not uart.claim_exclusive(): that also scans tcp_uart_id and would reject tcp_uart's own platforms.
    full = fv.full_config.get()
    link_id = str(config[CONF_TCP_UART_ID])
    used = full.data.setdefault(DOMAIN, set())
    if link_id in used:
        raise cv.Invalid(
            f"The tcp_uart '{link_id}' is already used by another '{DOMAIN}' entry. "
            "One adapter serves all devices on the link.",
            [CONF_TCP_UART_ID],
        )
    used.add(link_id)
    # Grouped CI builds share links, as in uart.claim_exclusive().
    if CORE.testing_mode:
        return
    for domain, domain_conf in full.items():
        if domain != DOMAIN and uart.subtree_references_uart(domain_conf, link_id):
            raise cv.Invalid(
                f"The tcp_uart '{link_id}' is also used by '{domain}'. "
                f"{DOMAIN} requires exclusive use of that link.",
                [CONF_TCP_UART_ID],
            )


def _link_hubs(full: ConfigType, link_id: str) -> list[ConfigType]:
    """The modbus hubs that use this link."""
    return [
        hub
        for hub in full.get(modbus.DOMAIN) or []
        if str(hub[CONF_UART_ID]) == link_id
    ]


def _final_validate(config: ConfigType) -> None:
    _claim_link(config)
    # The hub's write is a request in one role and a reply in the other.
    want = config[CONF_ROLE]
    for hub in _link_hubs(fv.full_config.get(), str(config[CONF_ID])):
        if hub[CONF_ROLE] == want:
            continue
        raise cv.Invalid(
            f"The modbus hub on this link must use role: {want}. A client link "
            "sends the hub's write as a new request. A server link sends it as "
            "the reply, with the request's transaction id",
            [CONF_ROLE],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


def _served_units(full: ConfigType, link_id: str) -> list[int]:
    """Addresses of the server devices on the hubs that use this link."""
    hubs = {str(hub[CONF_ID]) for hub in _link_hubs(full, link_id)}
    return sorted(
        {
            item[CONF_ADDRESS]
            for domain in full.values()
            for item in (domain if isinstance(domain, list) else [domain])
            if isinstance(item, dict)
            and CONF_ADDRESS in item
            and str(item.get(modbus.CONF_MODBUS_ID, "")) in hubs
        }
    )


def _reply_timeout_ms(full: ConfigType) -> int:
    """Server: room for one transaction ahead of a forwarded request on a client hub, then its own."""
    # A client hub on a client link only talks Modbus TCP, never on a bridge path.
    tcp_links = {
        str(link[CONF_ID])
        for link in full.get(DOMAIN) or []
        if link[CONF_ROLE] == "client"
    }
    waits = [
        hub[modbus.CONF_TURNAROUND_TIME].total_milliseconds
        + hub[modbus.CONF_SEND_WAIT_TIME].total_milliseconds
        for hub in full.get(modbus.DOMAIN) or []
        if hub[CONF_ROLE] == "client" and str(hub[CONF_UART_ID]) not in tcp_links
    ]
    # One second for the frames and the reply path, as without a client hub.
    return DEFAULT_REPLY_TIMEOUT_MS + 2 * max(waits, default=0)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_TCP_UART_ID])
    server = config[CONF_ROLE] == "server"
    var = await cg.new_component(config, parent, server)
    if debug := config.get(CONF_DEBUG):
        cg.add_global(uart.uart_ns.using)
        await uart.debug_to_code(debug, var)
    if server:
        cg.add(var.set_reply_timeout(_reply_timeout_ms(CORE.config)))
        if units := _served_units(CORE.config, str(config[CONF_ID])):
            arr = cg.shared_progmem_array(
                "modbus_tcp_uart_units", cg.uint8, cg.ArrayInitializer(*units)
            )
            cg.add(var.set_units(arr, len(units)))
    # The reader takes these in setup(); every cg.add() runs before that.
    parent_config = CORE.config.get_config_for_path(
        CORE.config.get_path_for_id(config[CONF_TCP_UART_ID])[:-1]
    )
    cg.add(var.set_baud_rate(parent_config[CONF_BAUD_RATE]))
    cg.add(var.set_data_bits(parent_config[CONF_DATA_BITS]))
    cg.add(var.set_stop_bits(parent_config[CONF_STOP_BITS]))
    cg.add(var.set_parity(parent_config[CONF_PARITY]))
