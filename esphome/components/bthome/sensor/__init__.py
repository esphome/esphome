import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACCURACY_DECIMALS,
    CONF_DEVICE_CLASS,
    CONF_SOURCE_ID,
    CONF_STATE_CLASS,
    CONF_TYPE,
    CONF_UNIT_OF_MEASUREMENT,
)
from esphome.types import ConfigType

from .. import BTHomeRemoteObject, RemoteDevice, add_handler, client_ns
from ..bthome import (
    SENSOR_OBJECT_ALIASES,
    SENSOR_OBJECT_TYPES,
    bthome_object_type_expression,
    bthome_object_type_validator,
)

CODEOWNERS = ["@jpeletier"]

DEPENDENCIES = ["bthome", "sensor"]

BTHomeSensor = client_ns.class_("BTHomeSensor", BTHomeRemoteObject, sensor.Sensor)


def _apply_object_type_defaults(config: ConfigType) -> ConfigType:
    """Fill in sensor schema defaults based on the chosen object_type, if not already set."""
    obj = SENSOR_OBJECT_TYPES[config[CONF_TYPE]]
    config = dict(config)
    if CONF_UNIT_OF_MEASUREMENT not in config:
        config[CONF_UNIT_OF_MEASUREMENT] = obj.unit
    if CONF_ACCURACY_DECIMALS not in config:
        config[CONF_ACCURACY_DECIMALS] = obj.accuracy_decimals
    if CONF_DEVICE_CLASS not in config and obj.device_class is not None:
        config[CONF_DEVICE_CLASS] = obj.device_class
    if CONF_STATE_CLASS not in config:
        config[CONF_STATE_CLASS] = sensor.validate_state_class(obj.state_class)
    return config


CONFIG_SCHEMA = cv.All(
    sensor.sensor_schema(class_=BTHomeSensor).extend(
        {
            cv.Required(CONF_SOURCE_ID): cv.use_id(RemoteDevice),
            cv.Required(CONF_TYPE): bthome_object_type_validator(
                SENSOR_OBJECT_TYPES, SENSOR_OBJECT_ALIASES
            ),
        }
    ),
    _apply_object_type_defaults,
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    object_type_key = config[CONF_TYPE]
    cg.add(var.set_object_type(bthome_object_type_expression(object_type_key)))
    add_handler(
        var,
        config[CONF_SOURCE_ID],
        SENSOR_OBJECT_TYPES[object_type_key].object_id,
    )
