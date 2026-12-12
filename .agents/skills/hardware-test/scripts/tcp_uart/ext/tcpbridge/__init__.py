import esphome.codegen as cg
from esphome.components import socket, uart
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE
from esphome.types import ConfigType

DEPENDENCIES = ["uart"]
DOMAIN = "tcpbridge"

ns = cg.esphome_ns.namespace("tcpbridge")
TcpBridge = ns.class_("TcpBridge", cg.Component)
TcpUart = cg.esphome_ns.namespace("tcp_uart").class_("TcpUart")


def _consume_self_socket(config: ConfigType) -> ConfigType:
    # The ESP32 self-connect opens an outbound socket on top of tcp_uart's own
    if config["self_port"] and CORE.is_esp32:
        socket.consume_sockets(1, "tcpbridge")(config)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TcpBridge),
            cv.Required("tcp_id"): cv.use_id(TcpUart),
            cv.Inclusive("dev_uart", "wire"): cv.use_id(uart.UARTComponent),
            cv.Inclusive("resp_uart", "wire"): cv.use_id(uart.UARTComponent),
            cv.Optional("turns", default=False): cv.boolean,
            cv.Optional("self_port", default=0): cv.int_range(min=0, max=65535),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _consume_self_socket,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_tcp(await cg.get_variable(config["tcp_id"])))
    if (dev := config.get("dev_uart")) is not None:
        cg.add(var.set_dev(await cg.get_variable(dev)))
        cg.add(var.set_resp(await cg.get_variable(config["resp_uart"])))
    else:
        cg.add(var.use_mem_uarts())
    cg.add(var.set_self_port(config["self_port"]))
    if config["turns"]:
        cg.add_define("TCPB_TURNS")
