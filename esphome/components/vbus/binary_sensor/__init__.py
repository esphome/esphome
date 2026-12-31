import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_BINARY_SENSORS,
    CONF_CUSTOM,
    CONF_MODEL,
    DEVICE_CLASS_PROBLEM,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from .. import (
    CONF_DELTASOL_BS2,
    CONF_DELTASOL_BS_2009,
    CONF_DELTASOL_BS_PLUS,
    CONF_DELTASOL_C,
    CONF_DELTASOL_CS2,
    CONF_DELTASOL_CS4,
    CONF_DELTASOL_CS_PLUS,
    Field,
    add_custom_entities,
    custom_schema,
    listener_schema,
    new_listener,
    new_model_listener,
    vbus_ns,
)

DeltaSolBSensor = vbus_ns.class_("DeltaSolBSensor")
VBusCustom = vbus_ns.class_("VBusCustomBSensor")
VBusCustomSub = vbus_ns.class_("VBusCustomSubBSensor", binary_sensor.BinarySensor)

CONF_RELAY1 = "relay1"
CONF_RELAY2 = "relay2"
CONF_SENSOR1_ERROR = "sensor1_error"
CONF_SENSOR2_ERROR = "sensor2_error"
CONF_SENSOR3_ERROR = "sensor3_error"
CONF_SENSOR4_ERROR = "sensor4_error"
CONF_COLLECTOR_MAX = "collector_max"
CONF_COLLECTOR_MIN = "collector_min"
CONF_COLLECTOR_FROST = "collector_frost"
CONF_TUBE_COLLECTOR = "tube_collector"
CONF_RECOOLING = "recooling"
CONF_HQM = "hqm"
CONF_FROST_PROTECTION_ACTIVE = "frost_protection_active"

RELAY_SCHEMA = binary_sensor.binary_sensor_schema()
ERROR_SCHEMA = binary_sensor.binary_sensor_schema(
    device_class=DEVICE_CLASS_PROBLEM,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)
OPTION_SCHEMA = binary_sensor.binary_sensor_schema(
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)

# Each binary sensor key a model can have and its schema.
BSENSOR_FIELDS = {
    CONF_RELAY1: RELAY_SCHEMA,
    CONF_RELAY2: RELAY_SCHEMA,
    CONF_SENSOR1_ERROR: ERROR_SCHEMA,
    CONF_SENSOR2_ERROR: ERROR_SCHEMA,
    CONF_SENSOR3_ERROR: ERROR_SCHEMA,
    CONF_SENSOR4_ERROR: ERROR_SCHEMA,
    CONF_COLLECTOR_MAX: OPTION_SCHEMA,
    CONF_COLLECTOR_MIN: OPTION_SCHEMA,
    CONF_COLLECTOR_FROST: OPTION_SCHEMA,
    CONF_TUBE_COLLECTOR: OPTION_SCHEMA,
    CONF_RECOOLING: OPTION_SCHEMA,
    CONF_HQM: OPTION_SCHEMA,
    CONF_FROST_PROTECTION_ACTIVE: OPTION_SCHEMA,
}


def _sensor_errors(offset: int) -> dict[str, Field]:
    """The four sensor failure flags, which every model reports as bits 0 to 3 of one byte."""
    return {
        CONF_SENSOR1_ERROR: Field(offset, 0x01),
        CONF_SENSOR2_ERROR: Field(offset, 0x02),
        CONF_SENSOR3_ERROR: Field(offset, 0x04),
        CONF_SENSOR4_ERROR: Field(offset, 0x08),
    }


# Model -> the payload byte and bit mask of each binary sensor it offers.
MODELS = {
    CONF_DELTASOL_BS_PLUS: {
        CONF_RELAY1: Field(10, 0x01),
        CONF_RELAY2: Field(10, 0x02),
        **_sensor_errors(11),
        CONF_COLLECTOR_MAX: Field(15, 0x01),
        CONF_COLLECTOR_MIN: Field(15, 0x02),
        CONF_COLLECTOR_FROST: Field(15, 0x04),
        CONF_TUBE_COLLECTOR: Field(15, 0x08),
        CONF_RECOOLING: Field(15, 0x10),
        CONF_HQM: Field(15, 0x20),
    },
    CONF_DELTASOL_BS_2009: {
        **_sensor_errors(20),
        CONF_FROST_PROTECTION_ACTIVE: Field(25, 0x01),
    },
    CONF_DELTASOL_BS2: _sensor_errors(10),
    CONF_DELTASOL_C: _sensor_errors(10),
    CONF_DELTASOL_CS2: _sensor_errors(18),
    CONF_DELTASOL_CS4: _sensor_errors(20),
    CONF_DELTASOL_CS_PLUS: _sensor_errors(20),
}

CONFIG_SCHEMA = cv.typed_schema(
    {
        **{
            model: listener_schema(
                DeltaSolBSensor,
                {cv.Optional(key): BSENSOR_FIELDS[key] for key in fields},
            )
            for model, fields in MODELS.items()
        },
        CONF_CUSTOM: custom_schema(
            VBusCustom,
            VBusCustomSub,
            CONF_BINARY_SENSORS,
            binary_sensor.binary_sensor_schema(),
        ),
    },
    key=CONF_MODEL,
    lower=True,
    space="_",
)


async def to_code(config: ConfigType) -> None:
    # MODELS holds only the built-in models; the `custom` model takes the else branch.
    if (fields := MODELS.get(config[CONF_MODEL])) is not None:
        await new_model_listener(config, fields, binary_sensor.new_binary_sensor)
    else:
        var = await new_listener(config)
        await add_custom_entities(
            var, config[CONF_BINARY_SENSORS], binary_sensor.new_binary_sensor, cg.bool_
        )
