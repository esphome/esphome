import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_TARGET, DEVICE_CLASS_OCCUPANCY
from esphome.types import ConfigType

from . import CONF_RD03D_ID, RD03DComponent

DEPENDENCIES = ["rd03d"]

MAX_TARGETS = 3

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_RD03D_ID): cv.use_id(RD03DComponent),
        cv.Optional(CONF_TARGET): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_OCCUPANCY,
        ),
    }
).extend(
    cv.indexed_keys(
        "target_{}",
        MAX_TARGETS,
        binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_OCCUPANCY),
    )
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_RD03D_ID])

    binary_sensors = binary_sensor.sub_binary_sensors(config, hub=hub)
    await binary_sensors(CONF_TARGET)
    await binary_sensors.indexed(
        cv.numbered_keys("target_{}", MAX_TARGETS), prefix="target"
    )
