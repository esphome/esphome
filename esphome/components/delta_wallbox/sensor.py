import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_ENERGY, CONF_MAX_CURRENT, CONF_POWER, UNIT_AMPERE
from esphome.types import ConfigType

from . import CONF_DELTA_WALLBOX_ID, DeltaWallbox

DEPENDENCIES = ["delta_wallbox"]

CONF_CHARGING_TIME = "charging_time"
CONF_CHARGER_STATE = "charger_state"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_DELTA_WALLBOX_ID): cv.use_id(DeltaWallbox),
        cv.Optional(CONF_CHARGER_STATE): sensor.sensor_schema(
            accuracy_decimals=0,
        ),
        cv.Optional(CONF_MAX_CURRENT): sensor.sensor_schema(
            unit_of_measurement=UNIT_AMPERE,
            accuracy_decimals=1,
        ),
        cv.Optional(CONF_POWER): sensor.sensor_schema(
            kind=sensor.POWER_KW, accuracy_decimals=2
        ),
        cv.Optional(CONF_ENERGY): sensor.sensor_schema(
            kind=sensor.ENERGY_KWH, accuracy_decimals=2
        ),
        cv.Optional(CONF_CHARGING_TIME): sensor.sensor_schema(kind=sensor.DURATION_MIN),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DELTA_WALLBOX_ID])
    await sensor.sub_sensors(config, hub=hub).each(
        CONF_CHARGER_STATE,
        CONF_MAX_CURRENT,
        CONF_POWER,
        CONF_ENERGY,
        CONF_CHARGING_TIME,
    )
