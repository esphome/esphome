from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.cpp_generator import (
    AssignmentExpression,
    HexIntLiteral,
    VariableDeclarationExpression,
)
from esphome.types import ConfigType

from .. import (
    CONF_BQ25896_ID,
    DUMP,
    DUMP_TAG,
    STATUS,
    STATUS_PUBLISHER,
    SYSTEM_STATUS,
    BQ25896BaseSchema,
    bq25896_ns,
)

DEPENDENCIES = ["bq25896"]
_TEXT_SENSOR_TYPE = cg.RawExpression('LOG_STR_LITERAL("Text Sensor")')

CONF_BUS_STATUS = "bus_status"
CONF_CHARGE_STATUS = "charge_status"
ICON_BATTERY_CHARGING = "mdi:battery-charging"
ICON_POWER_PLUG = "mdi:power-plug"

# Key, C++ function that turns REG0B into a string index, icon
_FIELDS = (
    (CONF_CHARGE_STATUS, bq25896_ns.charge_status_index, ICON_BATTERY_CHARGING),
    (CONF_BUS_STATUS, bq25896_ns.bus_status_index, ICON_POWER_PLUG),
)

CONFIG_SCHEMA = cv.All(
    BQ25896BaseSchema.extend(
        {
            cv.Optional(key): text_sensor.text_sensor_schema(icon=icon)
            for key, _, icon in _FIELDS
        }
    ),
    cv.has_at_least_one_key(*(key for key, _, _ in _FIELDS)),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_BQ25896_ID])
    sensors = text_sensor.sub_text_sensors(config)
    for key, index, _ in _FIELDS:
        if (var := await sensors(key, None)) is None:
            continue
        last = cg.MockObj(f"esphome__{var}__last")
        # 0xFF so the first poll publishes
        declaration = VariableDeclarationExpression(cg.uint8, "", last, static=True)
        STATUS_PUBLISHER.add(
            hub, AssignmentExpression(None, None, declaration, HexIntLiteral(0xFF))
        )
        STATUS_PUBLISHER.add(
            hub,
            bq25896_ns.publish_status_text(
                parent_ref(var), last, index(STATUS[SYSTEM_STATUS])
            ),
        )
        DUMP.add(
            hub,
            text_sensor.text_sensor_ns.log_text_sensor(
                DUMP_TAG, "  ", _TEXT_SENSOR_TYPE, parent_ref(var)
            ),
        )
