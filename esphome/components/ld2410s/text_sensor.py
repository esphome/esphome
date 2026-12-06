import esphome.codegen as cg
from esphome.components import text_sensor
from esphome.components.const import CONF_SERIAL_NUMBER
import esphome.config_validation as cv
from esphome.const import (
    CONF_VERSION,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_CHIP,
    ICON_MOTION_SENSOR,
)
from esphome.types import ConfigType

from . import (
    CONF_DETECTION_STATE,
    CONF_LD2410S_ID,
    STANDARD_OUTPUT_DEFINE,
    LD2410SComponent,
)

DEPENDENCIES = ["ld2410s"]

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    cv.Optional(CONF_VERSION): text_sensor.text_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon=ICON_CHIP
    ),
    # Clear, Presence check, Presence or Absence check
    cv.Optional(CONF_DETECTION_STATE): text_sensor.text_sensor_schema(
        icon=ICON_MOTION_SENSOR
    ),
    # Read each time the module is set up; "ICL_LP" on a module whose serial number was never written
    cv.Optional(CONF_SERIAL_NUMBER): text_sensor.text_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon=ICON_CHIP
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    text_sensors = text_sensor.sub_text_sensors(config)
    if CONF_VERSION in config:
        cg.add_define("USE_LD2410S_VERSION")
    await text_sensors(CONF_VERSION, hub.set_version_text_sensor)
    if CONF_DETECTION_STATE in config:
        cg.add_define(STANDARD_OUTPUT_DEFINE)
    await text_sensors(CONF_DETECTION_STATE, hub.set_detection_state_text_sensor)
    if CONF_SERIAL_NUMBER in config:
        # Read only on firmware 1.1.1, which the parameter code checks
        cg.add_define("USE_LD2410S_SERIAL_NUMBER")
        cg.add_define("USE_LD2410S_PARAMETERS")
    await text_sensors(CONF_SERIAL_NUMBER, hub.set_serial_number_text_sensor)
