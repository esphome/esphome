from esphome import pins
import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_WAKEUP_PIN
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["i2c"]
DOMAIN = "tps65185"
MULTI_CONF = True

CONF_POWER_GOOD_PIN = "power_good_pin"
CONF_PWRUP_PIN = "pwrup_pin"
CONF_TPS65185_ID = "tps65185_id"
CONF_VCOM = "vcom"
CONF_VCOM_CTRL_PIN = "vcom_ctrl_pin"

tps65185_ns = cg.esphome_ns.namespace("tps65185")
TPS65185 = tps65185_ns.class_("TPS65185", cg.Component, i2c.I2CDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TPS65185),
            cv.Required(CONF_WAKEUP_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_PWRUP_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_VCOM_CTRL_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_POWER_GOOD_PIN): pins.gpio_input_pin_schema,
            # The output is always negative, so either sign is accepted
            cv.Required(CONF_VCOM): cv.All(cv.voltage, cv.Range(min=-5.11, max=5.11)),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x68))
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(
        config[CONF_ID],
        await cg.gpio_pin_expression(config[CONF_WAKEUP_PIN]),
        await cg.gpio_pin_expression(config[CONF_PWRUP_PIN]),
        await cg.gpio_pin_expression(config[CONF_VCOM_CTRL_PIN]),
        round(abs(config[CONF_VCOM]) * 100),
    )
    await cg.register_component(var, config)
    await i2c.register_i2c_device(var, config)
    await cg.add_pin(var.set_power_good_pin, config.get(CONF_POWER_GOOD_PIN))
