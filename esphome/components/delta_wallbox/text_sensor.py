import esphome.codegen as cg
from esphome.components import text_sensor
from esphome.components.const import CONF_ERROR_CODE, CONF_SERIAL_NUMBER
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_DELTA_WALLBOX_ID, DeltaWallbox

DEPENDENCIES = ["delta_wallbox"]

CONF_FW_VERSION = "fw_version"
CONF_BT_FW_VERSION = "bt_fw_version"
CONF_MODEL_NAME = "model_name"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_DELTA_WALLBOX_ID): cv.use_id(DeltaWallbox),
        cv.Optional(CONF_SERIAL_NUMBER): text_sensor.text_sensor_schema(),
        cv.Optional(CONF_FW_VERSION): text_sensor.text_sensor_schema(),
        cv.Optional(CONF_BT_FW_VERSION): text_sensor.text_sensor_schema(),
        cv.Optional(CONF_MODEL_NAME): text_sensor.text_sensor_schema(),
        cv.Optional(CONF_ERROR_CODE): text_sensor.text_sensor_schema(),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DELTA_WALLBOX_ID])
    await text_sensor.sub_text_sensors(config, hub=hub).each(
        CONF_SERIAL_NUMBER,
        CONF_FW_VERSION,
        CONF_BT_FW_VERSION,
        CONF_MODEL_NAME,
        CONF_ERROR_CODE,
    )
