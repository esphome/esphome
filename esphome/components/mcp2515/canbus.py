from esphome import pins
import esphome.codegen as cg
from esphome.components import canbus, spi
from esphome.components.canbus import CanbusComponent
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INTERRUPT_PIN,
    CONF_INVERTED,
    CONF_MODE,
    CONF_NUMBER,
)
from esphome.core import CORE
from esphome.types import ConfigType

CODEOWNERS = ["@mvturnho", "@danielschramm"]
DEPENDENCIES = ["spi"]

CONF_CLOCK = "clock"

mcp2515_ns = cg.esphome_ns.namespace("mcp2515")
mcp2515 = mcp2515_ns.class_("MCP2515", CanbusComponent, spi.SPIDevice)
CanClock = mcp2515_ns.enum("CAN_CLOCK")
McpMode = mcp2515_ns.enum("CANCTRL_REQOP_MODE")

CAN_CLOCK = CanClock.options("8MHZ", "12MHZ", "16MHZ", "20MHZ", prefix="MCP_")

MCP_MODE = McpMode.options("NORMAL", "LOOPBACK", "LISTENONLY", prefix="CANCTRL_REQOP_")


def _interrupt_capable(pin: ConfigType) -> ConfigType:
    # The driver reads INT as active low and wakes on its falling edge
    if pin[CONF_INVERTED]:
        raise cv.Invalid("The INT output is active low; remove 'inverted: true'")
    if CORE.is_esp8266 and pin[CONF_NUMBER] == 16:
        raise cv.Invalid(
            "GPIO16 on ESP8266 cannot raise interrupts; use another pin, or leave it out to poll the controller"
        )
    return pin


validate_interrupt_pin = cv.All(pins.internal_gpio_input_pin_schema, _interrupt_capable)

CONFIG_SCHEMA = canbus.CANBUS_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(mcp2515),
        cv.Optional(CONF_CLOCK, default="8MHZ"): cv.enum(CAN_CLOCK, upper=True),
        cv.Optional(CONF_MODE, default="NORMAL"): cv.enum(MCP_MODE, upper=True),
        cv.Optional(CONF_INTERRUPT_PIN): validate_interrupt_pin,
    }
).extend(spi.spi_device_schema(True))


async def to_code(config: ConfigType) -> None:
    rhs = mcp2515.new()
    var = cg.Pvariable(config[CONF_ID], rhs)
    await canbus.register_canbus(var, config, reports_status=True)
    if CONF_CLOCK in config:
        canclock = CAN_CLOCK[config[CONF_CLOCK]]
        cg.add(var.set_mcp_clock(canclock))
    if CONF_MODE in config:
        mode = MCP_MODE[config[CONF_MODE]]
        cg.add(var.set_mcp_mode(mode))

    await spi.register_spi_device(var, config)
    # Each build compiles only the receive path its configs use
    if (interrupt_pin := config.get(CONF_INTERRUPT_PIN)) is not None:
        cg.add_define("USE_MCP2515_INTERRUPT")
        await cg.add_pin(var.set_interrupt_pin, interrupt_pin)
    else:
        cg.add_define("USE_MCP2515_POLLING")
