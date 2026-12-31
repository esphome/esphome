import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_CUSTOM,
    CONF_MODEL,
    CONF_SENSORS,
    CONF_TIME,
    CONF_VERSION,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_PERCENT,
    ICON_RADIATOR,
    ICON_THERMOMETER,
    ICON_TIMER,
    STATE_CLASS_MEASUREMENT,
    UNIT_PERCENT,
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
    add_custom_entities,
    custom_schema,
    listener_schema,
    new_listener,
    vbus_ns,
)

DeltaSol_BS_Plus = vbus_ns.class_("DeltaSolBSPlusSensor")
DeltaSol_BS_2009 = vbus_ns.class_("DeltaSolBS2009Sensor")
DeltaSol_BS2 = vbus_ns.class_("DeltaSolBS2Sensor")
DeltaSol_C = vbus_ns.class_("DeltaSolCSensor")
DeltaSol_CS2 = vbus_ns.class_("DeltaSolCS2Sensor")
DeltaSol_CS4 = vbus_ns.class_("DeltaSolCS4Sensor")
DeltaSol_CS_Plus = vbus_ns.class_("DeltaSolCSPlusSensor")
VBusCustom = vbus_ns.class_("VBusCustomSensor")
VBusCustomSub = vbus_ns.class_("VBusCustomSubSensor", sensor.Sensor)

CONF_FLOW_RATE = "flow_rate"
CONF_HEAT_QUANTITY = "heat_quantity"
CONF_OPERATING_HOURS = "operating_hours"
CONF_OPERATING_HOURS_1 = "operating_hours_1"
CONF_OPERATING_HOURS_2 = "operating_hours_2"
CONF_PUMP_SPEED = "pump_speed"
CONF_PUMP_SPEED_1 = "pump_speed_1"
CONF_PUMP_SPEED_2 = "pump_speed_2"
CONF_TEMPERATURE_1 = "temperature_1"
CONF_TEMPERATURE_2 = "temperature_2"
CONF_TEMPERATURE_3 = "temperature_3"
CONF_TEMPERATURE_4 = "temperature_4"
CONF_TEMPERATURE_5 = "temperature_5"

_TEMPERATURE_SCHEMA = sensor.sensor_schema(
    kind=sensor.TEMPERATURE, icon=ICON_THERMOMETER
)
_PUMP_SPEED_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_PERCENT,
    icon=ICON_PERCENT,
    accuracy_decimals=0,
    state_class=STATE_CLASS_MEASUREMENT,
)
_OPERATING_HOURS_SCHEMA = sensor.sensor_schema(kind=sensor.DURATION_H)

# Each sensor key a model can have and its schema; the C++ setter is set_<key>_sensor.
SENSORS = {
    CONF_TEMPERATURE_1: _TEMPERATURE_SCHEMA,
    CONF_TEMPERATURE_2: _TEMPERATURE_SCHEMA,
    CONF_TEMPERATURE_3: _TEMPERATURE_SCHEMA,
    CONF_TEMPERATURE_4: _TEMPERATURE_SCHEMA,
    CONF_TEMPERATURE_5: _TEMPERATURE_SCHEMA,
    CONF_PUMP_SPEED: _PUMP_SPEED_SCHEMA,
    CONF_PUMP_SPEED_1: _PUMP_SPEED_SCHEMA,
    CONF_PUMP_SPEED_2: _PUMP_SPEED_SCHEMA,
    CONF_OPERATING_HOURS: _OPERATING_HOURS_SCHEMA,
    CONF_OPERATING_HOURS_1: _OPERATING_HOURS_SCHEMA,
    CONF_OPERATING_HOURS_2: _OPERATING_HOURS_SCHEMA,
    CONF_HEAT_QUANTITY: sensor.sensor_schema(
        kind=sensor.ENERGY_WH, icon=ICON_RADIATOR, accuracy_decimals=0
    ),
    CONF_TIME: sensor.sensor_schema(
        kind=sensor.DURATION_MIN,
        icon=ICON_TIMER,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    CONF_VERSION: sensor.sensor_schema(
        accuracy_decimals=2,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    CONF_FLOW_RATE: sensor.sensor_schema(
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
}

_DUAL_PUMP = (
    CONF_PUMP_SPEED_1,
    CONF_PUMP_SPEED_2,
    CONF_OPERATING_HOURS_1,
    CONF_OPERATING_HOURS_2,
)
_T1_T4 = (
    CONF_TEMPERATURE_1,
    CONF_TEMPERATURE_2,
    CONF_TEMPERATURE_3,
    CONF_TEMPERATURE_4,
)

# Model: (class, sensors in registration order).
MODELS = {
    CONF_DELTASOL_BS_PLUS: (
        DeltaSol_BS_Plus,
        (*_T1_T4, *_DUAL_PUMP, CONF_HEAT_QUANTITY, CONF_TIME, CONF_VERSION),
    ),
    CONF_DELTASOL_BS_2009: (
        DeltaSol_BS_2009,
        (*_T1_T4, *_DUAL_PUMP, CONF_HEAT_QUANTITY, CONF_TIME, CONF_VERSION),
    ),
    CONF_DELTASOL_BS2: (
        DeltaSol_BS2,
        (*_T1_T4, *_DUAL_PUMP, CONF_HEAT_QUANTITY, CONF_VERSION),
    ),
    CONF_DELTASOL_C: (
        DeltaSol_C,
        (*_T1_T4, *_DUAL_PUMP, CONF_HEAT_QUANTITY, CONF_TIME),
    ),
    CONF_DELTASOL_CS2: (
        DeltaSol_CS2,
        (
            *_T1_T4,
            CONF_PUMP_SPEED,
            CONF_OPERATING_HOURS,
            CONF_HEAT_QUANTITY,
            CONF_VERSION,
        ),
    ),
    CONF_DELTASOL_CS4: (
        DeltaSol_CS4,
        (
            *_T1_T4,
            CONF_TEMPERATURE_5,
            *_DUAL_PUMP,
            CONF_HEAT_QUANTITY,
            CONF_TIME,
            CONF_VERSION,
            CONF_FLOW_RATE,
        ),
    ),
    CONF_DELTASOL_CS_PLUS: (
        DeltaSol_CS_Plus,
        (
            *_T1_T4,
            CONF_TEMPERATURE_5,
            *_DUAL_PUMP,
            CONF_HEAT_QUANTITY,
            CONF_TIME,
            CONF_VERSION,
            CONF_FLOW_RATE,
        ),
    ),
}


CONFIG_SCHEMA = cv.typed_schema(
    {
        **{
            model: listener_schema(
                class_, {cv.Optional(key): SENSORS[key] for key in keys}
            )
            for model, (class_, keys) in MODELS.items()
        },
        CONF_CUSTOM: custom_schema(
            VBusCustom, VBusCustomSub, CONF_SENSORS, sensor.sensor_schema()
        ),
    },
    key=CONF_MODEL,
    lower=True,
    space="_",
)


async def to_code(config: ConfigType) -> None:
    var = await new_listener(config)
    # MODELS holds only the built-in models; the `custom` model takes the else branch.
    if (model := MODELS.get(config[CONF_MODEL])) is not None:
        await sensor.sub_sensors(config, hub=var).each(*model[1])
    else:
        await add_custom_entities(
            var, config[CONF_SENSORS], sensor.new_sensor, cg.float_
        )
