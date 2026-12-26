import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL
from esphome.types import ConfigType

CODEOWNERS = ["@allen1279960730"]
DEPENDENCIES = ["i2c"]
DOMAIN = "m5stack_8encoder"
MULTI_CONF = True

CONF_M5STACK_8ENCODER_ID = "m5stack_8encoder_id"
m5stack_8encoder_ns = cg.esphome_ns.namespace("m5stack_8encoder")
M5Stack8Encoder = m5stack_8encoder_ns.class_(
    "M5Stack8Encoder", cg.Component, i2c.I2CDevice
)
CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(M5Stack8Encoder),
            cv.Optional(
                CONF_UPDATE_INTERVAL, default="20ms"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x41))
)


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)
    cg.add(var.set_update_interval(config[CONF_UPDATE_INTERVAL]))
