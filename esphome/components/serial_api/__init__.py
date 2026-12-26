import esphome.codegen as cg
from esphome.components import api, network, socket, uart
import esphome.config_validation as cv
from esphome.const import CONF_UART_ID
from esphome.types import ConfigType

CODEOWNERS = ["@kbx81"]
DOMAIN = "serial_api"
DEPENDENCIES = ["api", "network", "uart"]
AUTO_LOAD = ["socket"]

CONF_PASSTHROUGH_UART_ID = "passthrough_uart_id"

serial_api_ns = cg.esphome_ns.namespace("serial_api")
SerialAPI = serial_api_ns.class_("SerialAPI", cg.Component, uart.UARTDevice)
SerialAPIPassthrough = serial_api_ns.class_("SerialAPIPassthrough", uart.UARTComponent)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SerialAPI),
            cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
            cv.Optional(CONF_PASSTHROUGH_UART_ID): cv.All(
                cv.declare_id(SerialAPIPassthrough), uart.mark_unclocked
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["esp32", "host"]),
    network.require_ipv4(DOMAIN),
    socket.consume_sockets(1, DOMAIN),
)


def _final_validate(config: ConfigType) -> None:
    # A second reader would take bytes out of the frames.
    uart.claim_exclusive(config, DOMAIN)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    socket.require_tcp_client_link()
    api.keep_loopback_clients()
    # A port such as USB has no real baud rate.
    if not uart.is_unclocked(config[CONF_UART_ID]):
        cg.add_define("USE_SERIAL_API_BAUD_RATE_WARNING")
    if (passthrough_id := config.get(CONF_PASSTHROUGH_UART_ID)) is not None:
        port = await cg.get_variable(config[CONF_UART_ID])
        cg.add(var.set_passthrough(cg.new_Pvariable(passthrough_id, port)))
