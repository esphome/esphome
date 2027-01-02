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
    MODELS as VBUS_MODELS,
    add_custom_entities,
    custom_schema,
    listener_schema,
    new_listener,
    vbus_ns,
)

DeltaSol = vbus_ns.class_("DeltaSolBSensor")
DeltaSol_BS_Plus = vbus_ns.class_("DeltaSolBSPlusBSensor", DeltaSol)
DeltaSol_BS_2009 = vbus_ns.class_("DeltaSolBS2009BSensor", DeltaSol)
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

# Configuration key -> schema of that value; the C++ setter is set_<key>_binary_sensor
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

SENSOR_ERRORS = [
    CONF_SENSOR1_ERROR,
    CONF_SENSOR2_ERROR,
    CONF_SENSOR3_ERROR,
    CONF_SENSOR4_ERROR,
]

# Model -> (C++ class, payload offset of the sensor error flags, supported fields)
MODELS = {
    CONF_DELTASOL_BS_PLUS: (
        DeltaSol_BS_Plus,
        11,
        [
            CONF_RELAY1,
            CONF_RELAY2,
            *SENSOR_ERRORS,
            CONF_COLLECTOR_MAX,
            CONF_COLLECTOR_MIN,
            CONF_COLLECTOR_FROST,
            CONF_TUBE_COLLECTOR,
            CONF_RECOOLING,
            CONF_HQM,
        ],
    ),
    CONF_DELTASOL_BS_2009: (
        DeltaSol_BS_2009,
        20,
        [*SENSOR_ERRORS, CONF_FROST_PROTECTION_ACTIVE],
    ),
    CONF_DELTASOL_BS2: (DeltaSol, 10, SENSOR_ERRORS),
    CONF_DELTASOL_C: (DeltaSol, 10, SENSOR_ERRORS),
    CONF_DELTASOL_CS2: (DeltaSol, 18, SENSOR_ERRORS),
    CONF_DELTASOL_CS4: (DeltaSol, 20, SENSOR_ERRORS),
    CONF_DELTASOL_CS_PLUS: (DeltaSol, 20, SENSOR_ERRORS),
}

CONFIG_SCHEMA = cv.typed_schema(
    {
        **{
            model: listener_schema(
                model_class,
                {cv.Optional(field): BSENSOR_FIELDS[field] for field in fields},
            )
            for model, (model_class, _, fields) in MODELS.items()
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
    if (model := MODELS.get(config[CONF_MODEL])) is not None:
        _, errors_offset, fields = model
        name = VBUS_MODELS[config[CONF_MODEL]].name
        var = await new_listener(
            config, cg.RawExpression(f'LOG_STR("{name}")'), errors_offset
        )
        await binary_sensor.sub_binary_sensors(config, hub=var).each(*fields)
    else:
        var = await new_listener(config)
        await add_custom_entities(
            var, config[CONF_BINARY_SENSORS], binary_sensor.new_binary_sensor, cg.bool_
        )
