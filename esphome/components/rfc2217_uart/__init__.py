import esphome.codegen as cg
from esphome.components import tcp_uart, uart
from esphome.components.const import CONF_ROLE
from esphome.components.tcp_uart import DOMAIN as TCP_UART_DOMAIN
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MAX_CONNECTIONS, CONF_UART_ID
from esphome.cpp_generator import MockObjClass
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@Bascht74"]
DEPENDENCIES = ["tcp_uart"]
DOMAIN = "rfc2217_uart"
MULTI_CONF = True

CONF_TCP_UART_ID = "tcp_uart_id"

rfc2217_uart_ns = cg.esphome_ns.namespace("rfc2217_uart")
Rfc2217Base = rfc2217_uart_ns.class_("Rfc2217Base", cg.Component)
Rfc2217Server = rfc2217_uart_ns.class_("Rfc2217Server", Rfc2217Base, uart.UARTDevice)

CONFIG_SCHEMA = cv.typed_schema(
    {
        "server": cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(Rfc2217Server),
                cv.Required(CONF_TCP_UART_ID): cv.use_id(tcp_uart.TcpUart),
                # The tcp_uart is a UART too, so there is never a single one to default to.
                cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
            }
        ).extend(cv.COMPONENT_SCHEMA),
    },
    key=CONF_ROLE,
    lower=True,
)


def _final_validate(config: ConfigType) -> None:
    # Another reader of either UART would split the bytes with this one.
    full_config = fv.full_config.get()
    uart_id = str(config[CONF_UART_ID])
    # usb_cdc_acm and ble_nus derive from UARTComponent directly but mark their id unclocked.
    if uart.is_unclocked(config[CONF_UART_ID]) or uart_id in {
        str(conf[CONF_ID]) for conf in full_config.get(TCP_UART_DOMAIN, [])
    }:
        raise cv.Invalid(
            "uart_id must be a hardware UART, not a tcp_uart or another virtual UART.",
            [CONF_UART_ID],
        )
    # One RFC 2217 session has one decoder and one line state; several connections would share them.
    link = full_config.get_config_for_path(
        full_config.get_path_for_id(config[CONF_TCP_UART_ID])[:-1]
    )
    if link.get(CONF_MAX_CONNECTIONS, 1) > 1:
        raise cv.Invalid(
            f"tcp_uart_id must have {CONF_MAX_CONNECTIONS} 1, an RFC 2217 session needs a single connection.",
            [CONF_TCP_UART_ID],
        )
    for key in (CONF_TCP_UART_ID, CONF_UART_ID):
        uart.claim_exclusive(config, DOMAIN, key)
    uart.final_validate_device_schema(DOMAIN, require_tx=True, require_rx=True)(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    tcp = await cg.get_variable(config[CONF_TCP_UART_ID])
    var = await uart.new_uart_component(config, tcp)
    # A hardware UART on ESP32 changes its line without a driver reinstall.
    full_id, _ = await cg.get_variable_with_full_id(config[CONF_UART_ID])
    if isinstance(full_id.type, MockObjClass) and full_id.type.inherits_from(
        uart.IDFUARTComponent
    ):
        cg.add(var.set_idf_uart(True))
