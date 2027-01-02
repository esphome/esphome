import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import (
    AXP2101_CHILD_SCHEMA,
    CONF_AXP2101_ID,
    REG_STATUS2,
    STATUS,
    STATUS_PUBLISHER,
    axp2101_ns,
)

DEPENDENCIES = ["axp2101"]

_KEY = "charge_status"
_FIELD = cg.RegisterField(register=REG_STATUS2, mask=0x07)
_STRINGS = axp2101_ns.namespace("AXP2101ChargeStrings")

CONFIG_SCHEMA = AXP2101_CHILD_SCHEMA.extend(
    {
        cv.Required(_KEY): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        )
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_AXP2101_ID])
    var = await text_sensor.sub_text_sensors(config)(_KEY, None)
    text_sensor.add_table_on_change(
        STATUS_PUBLISHER, hub, var, STATUS, _FIELD, table=_STRINGS, first=0
    )
