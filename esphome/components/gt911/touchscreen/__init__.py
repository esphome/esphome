from esphome import pins
import esphome.codegen as cg
from esphome.components import i2c, touchscreen
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INPUT,
    CONF_INTERRUPT_PIN,
    CONF_MODE,
    CONF_NUMBER,
    CONF_RESET_PIN,
)
from esphome.types import ConfigType

from .. import gt911_ns

GT911Touchscreen = gt911_ns.class_(
    "GT911Touchscreen",
    touchscreen.Touchscreen,
    i2c.I2CDevice,
)


def _default_interrupt_pin_to_input(config: ConfigType) -> ConfigType:
    # The interrupt pin is only driven during the reset pulse, to select the I2C address.
    # Without a reset pin it is only read, so it can be an input only pin (GPIO34-39 on the ESP32).
    if not isinstance(config, dict) or CONF_RESET_PIN in config:
        return config
    pin = config.get(CONF_INTERRUPT_PIN)
    if pin is None:
        return config
    if not isinstance(pin, dict):
        pin = {CONF_NUMBER: pin}
    if CONF_MODE not in pin:
        pin = {**pin, CONF_MODE: {CONF_INPUT: True}}
    return {**config, CONF_INTERRUPT_PIN: pin}


CONFIG_SCHEMA = cv.All(
    _default_interrupt_pin_to_input,
    touchscreen.TOUCHSCREEN_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(GT911Touchscreen),
            cv.Optional(CONF_INTERRUPT_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
        }
    ).extend(i2c.i2c_device_schema(0x5D)),
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await touchscreen.register_touchscreen(var, config)
    await i2c.register_i2c_device(var, config)

    await cg.add_pin(var.set_interrupt_pin, config.get(CONF_INTERRUPT_PIN))
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
