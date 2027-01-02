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
    Field,
    add_custom_entities,
    custom_schema,
    listener_schema,
    new_listener,
    new_model_listener,
    vbus_ns,
)

DeltaSolSensor = vbus_ns.class_("DeltaSolSensor")
SensorFormat = vbus_ns.enum("SensorFormat", is_class=True)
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

# Each sensor key a model can have and its schema.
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


def _u8(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_U8)


def _u16(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_U16, 2)


def _tenths(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_I16_TENTHS, 2)


def _hundredths(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_U16_HUNDREDTHS, 2)


def _wh_kwh_mwh(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_WH_KWH_MWH, 6)


def _wh_kwh(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_WH_KWH, 4)


def _u32(offset: int) -> Field:
    return Field(offset, SensorFormat.SENSOR_FORMAT_U32, 4)


# Every model reports temperatures 1 to 4 as the first four words of the payload.
_T1_T4 = {
    CONF_TEMPERATURE_1: _tenths(0),
    CONF_TEMPERATURE_2: _tenths(2),
    CONF_TEMPERATURE_3: _tenths(4),
    CONF_TEMPERATURE_4: _tenths(6),
}
_CS4 = {
    **_T1_T4,
    CONF_TEMPERATURE_5: _tenths(36),
    CONF_PUMP_SPEED_1: _u8(8),
    CONF_PUMP_SPEED_2: _u8(12),
    CONF_OPERATING_HOURS_1: _u16(10),
    CONF_OPERATING_HOURS_2: _u16(14),
    CONF_HEAT_QUANTITY: _u32(28),
    CONF_TIME: _u16(22),
    CONF_VERSION: _hundredths(32),
    CONF_FLOW_RATE: _u16(38),
}

# Model -> the payload field of each sensor it offers. Fields are published in this order, which
# must not change: an on_value automation may read another sensor of the same telegram.
MODELS = {
    CONF_DELTASOL_BS_PLUS: {
        **_T1_T4,
        CONF_PUMP_SPEED_1: _u8(8),
        CONF_PUMP_SPEED_2: _u8(9),
        CONF_OPERATING_HOURS_1: _u16(16),
        CONF_OPERATING_HOURS_2: _u16(18),
        CONF_HEAT_QUANTITY: _wh_kwh_mwh(20),
        CONF_TIME: _u16(12),
        CONF_VERSION: _hundredths(26),
    },
    CONF_DELTASOL_BS_2009: {
        **_T1_T4,
        CONF_PUMP_SPEED_1: _u8(8),
        CONF_PUMP_SPEED_2: _u8(12),
        CONF_OPERATING_HOURS_1: _u16(10),
        CONF_OPERATING_HOURS_2: _u16(18),
        CONF_HEAT_QUANTITY: _wh_kwh(28),
        CONF_TIME: _u16(22),
        CONF_VERSION: _hundredths(32),
    },
    CONF_DELTASOL_BS2: {
        **_T1_T4,
        CONF_PUMP_SPEED_1: _u8(8),
        CONF_PUMP_SPEED_2: _u8(9),
        CONF_OPERATING_HOURS_1: _u16(12),
        CONF_OPERATING_HOURS_2: _u16(14),
        CONF_HEAT_QUANTITY: _wh_kwh_mwh(16),
        CONF_VERSION: _hundredths(24),
    },
    CONF_DELTASOL_C: {
        **_T1_T4,
        CONF_PUMP_SPEED_1: _u8(8),
        CONF_PUMP_SPEED_2: _u8(9),
        CONF_OPERATING_HOURS_1: _u16(12),
        CONF_OPERATING_HOURS_2: _u16(14),
        CONF_HEAT_QUANTITY: _wh_kwh_mwh(16),
        CONF_TIME: _u16(22),
    },
    CONF_DELTASOL_CS2: {
        **_T1_T4,
        CONF_PUMP_SPEED: _u8(12),
        CONF_OPERATING_HOURS: _u16(14),
        CONF_HEAT_QUANTITY: _u32(24),
        CONF_VERSION: _hundredths(28),
    },
    CONF_DELTASOL_CS4: _CS4,
    CONF_DELTASOL_CS_PLUS: _CS4,
}


CONFIG_SCHEMA = cv.typed_schema(
    {
        **{
            model: listener_schema(
                DeltaSolSensor, {cv.Optional(key): SENSORS[key] for key in fields}
            )
            for model, fields in MODELS.items()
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
    # MODELS holds only the built-in models; the `custom` model takes the else branch.
    if (fields := MODELS.get(config[CONF_MODEL])) is not None:
        await new_model_listener(config, fields, sensor.new_sensor)
    else:
        var = await new_listener(config)
        await add_custom_entities(
            var, config[CONF_SENSORS], sensor.new_sensor, cg.float_
        )
