import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_LOG, CONF_PLATFORM, ENTITY_CATEGORY_DIAGNOSTIC
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_TSDB_ID, DOMAIN, TsdbComponent

DEPENDENCIES = ["tsdb"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_TSDB_ID): cv.use_id(TsdbComponent),
        cv.Optional(CONF_LOG): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
    }
)


def _final_validate(config: ConfigType) -> None:
    entries = fv.full_config.get().get("text_sensor", [])
    logs = [e for e in entries if e.get(CONF_PLATFORM) == DOMAIN and CONF_LOG in e]
    if len(logs) > 1:  # the hub keeps one pointer
        raise cv.Invalid("'log' is configured more than once")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_TSDB_ID])
    text_sensors = text_sensor.sub_text_sensors(config)
    await text_sensors(CONF_LOG, hub.set_log_sensor)
