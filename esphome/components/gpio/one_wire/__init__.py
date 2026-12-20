from esphome import pins
import esphome.codegen as cg
from esphome.components.one_wire import OneWireBus
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INVERTED, CONF_PIN
from esphome.types import ConfigType

from .. import gpio_ns

CODEOWNERS = ["@ssieb"]

GPIOOneWireBus = gpio_ns.class_("GPIOOneWireBus", OneWireBus, cg.Component)


def validate_open_drain_pin(config: ConfigType) -> ConfigType:
    if config.get(CONF_INVERTED):
        raise cv.Invalid("GPIO 1-Wire does not support inverted pins")
    return config


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(GPIOOneWireBus),
        cv.Required(CONF_PIN): cv.All(
            pins.internal_gpio_output_pin_schema, validate_open_drain_pin
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    await cg.add_pin(var.set_pin, config[CONF_PIN])
