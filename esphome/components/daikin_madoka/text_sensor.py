import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["number", "select"]

FIELDS = {
    "command_status": text_sensor.text_sensor_schema(
        icon="mdi:message-check-outline", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    )
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            **{cv.Optional(key): schema for key, schema in FIELDS.items()},
        }
    ),
    cv.has_at_least_one_key(*FIELDS),
)

FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=text_sensor.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka text_sensor entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_CONTROLS")
    await text_sensor.sub_text_sensors(config, hub=hub).each(*FIELDS)
