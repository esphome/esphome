import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL, CONF_TYPE
from esphome.types import ConfigType

from . import CONF_M5STACK_8ENCODER_ID, M5Stack8Encoder

DEPENDENCIES = ["m5stack_8encoder"]

_BASE_SCHEMA = binary_sensor.binary_sensor_schema().extend(
    {
        cv.GenerateID(CONF_M5STACK_8ENCODER_ID): cv.use_id(M5Stack8Encoder),
    }
)
CONFIG_SCHEMA = cv.typed_schema(
    {
        "button": _BASE_SCHEMA.extend(
            {cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=8)}
        ),
        "switch": _BASE_SCHEMA,
    },
    key=CONF_TYPE,
    lower=True,
)


async def to_code(config: ConfigType) -> None:
    var = await binary_sensor.new_binary_sensor(config)
    parent = await cg.get_variable(config[CONF_M5STACK_8ENCODER_ID])
    if config[CONF_TYPE] == "button":
        cg.add(parent.set_button(config[CONF_CHANNEL] - 1, var))
    else:
        cg.add(parent.set_switch(var))
