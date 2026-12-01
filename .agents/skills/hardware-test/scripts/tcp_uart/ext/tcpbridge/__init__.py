import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["uart"]
DOMAIN = "tcpbridge"

ns = cg.esphome_ns.namespace("tcpbridge")
TcpBridge = ns.class_("TcpBridge", cg.Component)
TcpUart = cg.esphome_ns.namespace("tcp_uart").class_("TcpUart")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(TcpBridge),
        cv.Required("tcp_id"): cv.use_id(TcpUart),
        cv.Optional("dev_uart"): cv.use_id(uart.UARTComponent),
        cv.Optional("resp_uart"): cv.use_id(uart.UARTComponent),
        cv.Optional("turns", default=False): cv.boolean,
        cv.Optional("self_port", default=0): cv.int_range(min=0, max=65535),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_tcp(await cg.get_variable(config["tcp_id"])))
    if "dev_uart" in config:
        cg.add(var.set_dev(await cg.get_variable(config["dev_uart"])))
        cg.add(var.set_resp(await cg.get_variable(config["resp_uart"])))
    else:
        cg.add(var.use_mem_uarts())
    cg.add(var.set_self_port(config["self_port"]))
    if config["turns"]:
        cg.add_define("TCPB_TURNS")
