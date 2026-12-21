import logging
import math
import struct
from typing import Any, NamedTuple

from esphome import automation
import esphome.codegen as cg
from esphome.components.const import CONF_B_CONSTANT
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_ABOVE,
    CONF_ACCURACY_DECIMALS,
    CONF_ALPHA,
    CONF_BASELINE,
    CONF_BELOW,
    CONF_CALIBRATION,
    CONF_DEVICE_CLASS,
    CONF_ENTITY_CATEGORY,
    CONF_EXPIRE_AFTER,
    CONF_FILTERS,
    CONF_FORCE_UPDATE,
    CONF_FROM,
    CONF_ICON,
    CONF_ID,
    CONF_IGNORE_OUT_OF_RANGE,
    CONF_MAX_VALUE,
    CONF_METHOD,
    CONF_MIN_VALUE,
    CONF_MQTT_ID,
    CONF_MULTIPLE,
    CONF_ON_RAW_VALUE,
    CONF_ON_VALUE,
    CONF_ON_VALUE_RANGE,
    CONF_OPTIMISTIC,
    CONF_PERIOD,
    CONF_QUANTILE,
    CONF_REFERENCE_RESISTANCE,
    CONF_REFERENCE_TEMPERATURE,
    CONF_SEND_EVERY,
    CONF_SEND_FIRST_AT,
    CONF_SENSOR_ID,
    CONF_STATE_CLASS,
    CONF_TEMPERATURE,
    CONF_TEMPERATURE_OFFSET,
    CONF_TIMEOUT,
    CONF_TO,
    CONF_TRIGGER_ID,
    CONF_TYPE_ID,
    CONF_UNIT_OF_MEASUREMENT,
    CONF_USE_FAHRENHEIT,
    CONF_VALUE,
    CONF_WINDOW_SIZE,
    DEVICE_CLASS_ABSOLUTE_HUMIDITY,
    DEVICE_CLASS_APPARENT_POWER,
    DEVICE_CLASS_AQI,
    DEVICE_CLASS_AREA,
    DEVICE_CLASS_ATMOSPHERIC_PRESSURE,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_BLOOD_GLUCOSE_CONCENTRATION,
    DEVICE_CLASS_CARBON_DIOXIDE,
    DEVICE_CLASS_CARBON_MONOXIDE,
    DEVICE_CLASS_CONDUCTIVITY,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_DATA_RATE,
    DEVICE_CLASS_DATA_SIZE,
    DEVICE_CLASS_DATE,
    DEVICE_CLASS_DISTANCE,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_ENERGY_DISTANCE,
    DEVICE_CLASS_ENERGY_STORAGE,
    DEVICE_CLASS_FREQUENCY,
    DEVICE_CLASS_GAS,
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_ILLUMINANCE,
    DEVICE_CLASS_IRRADIANCE,
    DEVICE_CLASS_MOISTURE,
    DEVICE_CLASS_MONETARY,
    DEVICE_CLASS_NITROGEN_DIOXIDE,
    DEVICE_CLASS_NITROGEN_MONOXIDE,
    DEVICE_CLASS_NITROUS_OXIDE,
    DEVICE_CLASS_OZONE,
    DEVICE_CLASS_PH,
    DEVICE_CLASS_PM1,
    DEVICE_CLASS_PM4,
    DEVICE_CLASS_PM10,
    DEVICE_CLASS_PM25,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_POWER_FACTOR,
    DEVICE_CLASS_PRECIPITATION,
    DEVICE_CLASS_PRECIPITATION_INTENSITY,
    DEVICE_CLASS_PRESSURE,
    DEVICE_CLASS_RADON,
    DEVICE_CLASS_REACTIVE_ENERGY,
    DEVICE_CLASS_REACTIVE_POWER,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_SOUND_PRESSURE,
    DEVICE_CLASS_SPEED,
    DEVICE_CLASS_SULPHUR_DIOXIDE,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_TEMPERATURE_DELTA,
    DEVICE_CLASS_TIMESTAMP,
    DEVICE_CLASS_UPTIME,
    DEVICE_CLASS_VOLATILE_ORGANIC_COMPOUNDS,
    DEVICE_CLASS_VOLATILE_ORGANIC_COMPOUNDS_PARTS,
    DEVICE_CLASS_VOLTAGE,
    DEVICE_CLASS_VOLUME,
    DEVICE_CLASS_VOLUME_FLOW_RATE,
    DEVICE_CLASS_VOLUME_STORAGE,
    DEVICE_CLASS_WATER,
    DEVICE_CLASS_WEIGHT,
    DEVICE_CLASS_WIND_DIRECTION,
    DEVICE_CLASS_WIND_SPEED,
    ENTITY_CATEGORY_CONFIG,
    ICON_CHEMICAL_WEAPON,
    ICON_MAGNET,
    ICON_RADIATOR,
    ICON_TIMER,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_AMPERE,
    UNIT_CELSIUS,
    UNIT_DECIBEL_MILLIWATT,
    UNIT_DEGREES,
    UNIT_HECTOPASCAL,
    UNIT_HERTZ,
    UNIT_HOUR,
    UNIT_KILOVOLT_AMPS,
    UNIT_KILOVOLT_AMPS_REACTIVE,
    UNIT_KILOVOLT_AMPS_REACTIVE_HOURS,
    UNIT_KILOWATT,
    UNIT_KILOWATT_HOURS,
    UNIT_LUX,
    UNIT_METER,
    UNIT_MICROGRAMS_PER_CUBIC_METER,
    UNIT_MICROTESLA,
    UNIT_MILLIMETER,
    UNIT_MINUTE,
    UNIT_OHM,
    UNIT_PARTS_PER_BILLION,
    UNIT_PARTS_PER_MILLION,
    UNIT_PERCENT,
    UNIT_SECOND,
    UNIT_VOLT,
    UNIT_VOLT_AMPS,
    UNIT_VOLT_AMPS_REACTIVE,
    UNIT_WATT,
    UNIT_WATT_HOURS,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    Lambda,
    coroutine_with_priority,
    entity_helpers,
)
from esphome.core.config import UNIT_OF_MEASUREMENT_MAX_LENGTH
from esphome.core.entity_helpers import (
    FollowEntity,
    SubEntities,
    entity_duplicate_validator,
    lazy_load_setup,
    lazy_load_validator,
    mqtt_component_class,
    queue_entity_register,
    setup_device_class,
    setup_entity,
    setup_unit_of_measurement,
)
from esphome.cpp_generator import MockObj, MockObjClass, SafeExpType, call_lambda
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType
from esphome.util import Registry

CODEOWNERS = ["@esphome/core"]
DOMAIN = "sensor"

DEVICE_CLASSES = [
    DEVICE_CLASS_ABSOLUTE_HUMIDITY,
    DEVICE_CLASS_APPARENT_POWER,
    DEVICE_CLASS_AQI,
    DEVICE_CLASS_AREA,
    DEVICE_CLASS_ATMOSPHERIC_PRESSURE,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_BLOOD_GLUCOSE_CONCENTRATION,
    DEVICE_CLASS_CARBON_DIOXIDE,
    DEVICE_CLASS_CARBON_MONOXIDE,
    DEVICE_CLASS_CONDUCTIVITY,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_DATA_RATE,
    DEVICE_CLASS_DATA_SIZE,
    DEVICE_CLASS_DATE,
    DEVICE_CLASS_DISTANCE,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_ENERGY_DISTANCE,
    DEVICE_CLASS_ENERGY_STORAGE,
    DEVICE_CLASS_FREQUENCY,
    DEVICE_CLASS_GAS,
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_ILLUMINANCE,
    DEVICE_CLASS_IRRADIANCE,
    DEVICE_CLASS_MOISTURE,
    DEVICE_CLASS_MONETARY,
    DEVICE_CLASS_NITROGEN_DIOXIDE,
    DEVICE_CLASS_NITROGEN_MONOXIDE,
    DEVICE_CLASS_NITROUS_OXIDE,
    DEVICE_CLASS_OZONE,
    DEVICE_CLASS_PH,
    DEVICE_CLASS_PM1,
    DEVICE_CLASS_PM10,
    DEVICE_CLASS_PM25,
    DEVICE_CLASS_PM4,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_POWER_FACTOR,
    DEVICE_CLASS_PRECIPITATION,
    DEVICE_CLASS_PRECIPITATION_INTENSITY,
    DEVICE_CLASS_PRESSURE,
    DEVICE_CLASS_RADON,
    DEVICE_CLASS_REACTIVE_ENERGY,
    DEVICE_CLASS_REACTIVE_POWER,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_SOUND_PRESSURE,
    DEVICE_CLASS_SPEED,
    DEVICE_CLASS_SULPHUR_DIOXIDE,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_TEMPERATURE_DELTA,
    DEVICE_CLASS_TIMESTAMP,
    DEVICE_CLASS_UPTIME,
    DEVICE_CLASS_VOLATILE_ORGANIC_COMPOUNDS,
    DEVICE_CLASS_VOLATILE_ORGANIC_COMPOUNDS_PARTS,
    DEVICE_CLASS_VOLTAGE,
    DEVICE_CLASS_VOLUME,
    DEVICE_CLASS_VOLUME_FLOW_RATE,
    DEVICE_CLASS_VOLUME_STORAGE,
    DEVICE_CLASS_WATER,
    DEVICE_CLASS_WEIGHT,
    DEVICE_CLASS_WIND_DIRECTION,
    DEVICE_CLASS_WIND_SPEED,
]

_LOGGER = logging.getLogger(__name__)
sensor_ns = cg.esphome_ns.namespace("sensor")
StateClasses = sensor_ns.enum("StateClass")
STATE_CLASSES = {
    "": StateClasses.STATE_CLASS_NONE,
    "measurement": StateClasses.STATE_CLASS_MEASUREMENT,
    "total_increasing": StateClasses.STATE_CLASS_TOTAL_INCREASING,
    "total": StateClasses.STATE_CLASS_TOTAL,
    "measurement_angle": StateClasses.STATE_CLASS_MEASUREMENT_ANGLE,
}
validate_state_class = cv.enum(STATE_CLASSES, lower=True, space="_")

IS_PLATFORM_COMPONENT = True


def validate_send_first_at(value):
    send_first_at = value.get(CONF_SEND_FIRST_AT)
    send_every = value[CONF_SEND_EVERY]
    if send_first_at is not None and send_first_at > send_every:
        raise cv.Invalid(
            f"send_first_at must be smaller than or equal to send_every! {send_first_at} <= {send_every}"
        )
    return value


FILTER_REGISTRY = Registry()
validate_filters = cv.validate_registry("filter", FILTER_REGISTRY)

# Default for streamed readings (radar sensors): hold the last value for a second so a dropped
# frame doesn't read as absence, then rate limit. Codegen turns the pair into one TimeoutThrottleFilter.
TIMEOUT_THROTTLE_FILTERS = [
    {"timeout": {"timeout": cv.TimePeriod(milliseconds=1000), "value": "last"}},
    {"throttle_with_priority": cv.TimePeriod(milliseconds=1000)},
]


def validate_datapoint(value):
    if isinstance(value, dict):
        return cv.Schema(
            {
                cv.Required(CONF_FROM): cv.float_,
                cv.Required(CONF_TO): cv.float_,
            }
        )(value)
    value = cv.string(value)
    if "->" not in value:
        raise cv.Invalid("Datapoint mapping must contain '->'")
    a, b = value.split("->", 1)
    a, b = a.strip(), b.strip()
    return validate_datapoint({CONF_FROM: cv.float_(a), CONF_TO: cv.float_(b)})


_SENSOR_ENTITY_CATEGORIES = {
    k: v for k, v in cv.ENTITY_CATEGORIES.items() if k != ENTITY_CATEGORY_CONFIG
}


@schema_extractor("enum")
def sensor_entity_category(value):
    if value == SCHEMA_EXTRACT:
        return _SENSOR_ENTITY_CATEGORIES
    return cv.enum(_SENSOR_ENTITY_CATEGORIES, lower=True)(value)


# Base
Sensor = sensor_ns.class_("Sensor", cg.EntityBase)
SensorPtr = Sensor.operator("ptr")

# Automations
ValueRangeBase = sensor_ns.class_("ValueRangeBase", automation.FiringComponent)

# Filters
Filter = sensor_ns.class_("Filter")
QuantileFilter = sensor_ns.class_("QuantileFilter", Filter)
MedianFilter = sensor_ns.class_("MedianFilter", Filter)
SkipInitialFilter = sensor_ns.class_("SkipInitialFilter", Filter)
MinFilter = sensor_ns.class_("MinFilter", Filter)
MaxFilter = sensor_ns.class_("MaxFilter", Filter)
SlidingWindowMovingAverageFilter = sensor_ns.class_(
    "SlidingWindowMovingAverageFilter", Filter
)
StreamingMinFilter = sensor_ns.class_("StreamingMinFilter", Filter)
StreamingMaxFilter = sensor_ns.class_("StreamingMaxFilter", Filter)
StreamingMovingAverageFilter = sensor_ns.class_("StreamingMovingAverageFilter", Filter)
ExponentialMovingAverageFilter = sensor_ns.class_(
    "ExponentialMovingAverageFilter", Filter
)
ThrottleAverageFilter = sensor_ns.class_("ThrottleAverageFilter", Filter)
ApplyFilter = sensor_ns.class_("ApplyFilter", Filter)
ConstFilterChain = sensor_ns.class_("ConstFilterChain", Filter)
APPLY_FILTER = automation.ApplyFilterDomain(
    FILTER_REGISTRY, ApplyFilter, cg.optional.template(cg.float_), ((cg.float_, "x"),)
)
ValueListFilter = sensor_ns.class_("ValueListFilter", Filter)
FilterOutValueFilter = sensor_ns.class_("FilterOutValueFilter", ValueListFilter)
ThrottleFilter = sensor_ns.class_("ThrottleFilter", Filter)
ThrottleWithPriorityFilter = sensor_ns.class_(
    "ThrottleWithPriorityFilter", ValueListFilter
)
ThrottleWithPriorityNanFilter = sensor_ns.class_(
    "ThrottleWithPriorityNanFilter", Filter
)
TimeoutFilterBase = sensor_ns.class_("TimeoutFilterBase", Filter, cg.Component)
TimeoutFilterLast = sensor_ns.class_("TimeoutFilterLast", TimeoutFilterBase)
TimeoutFilterConfigured = sensor_ns.class_("TimeoutFilterConfigured", TimeoutFilterBase)
TimeoutThrottleFilter = sensor_ns.class_("TimeoutThrottleFilter", TimeoutFilterLast)
DebounceFilter = sensor_ns.class_("DebounceFilter", Filter)
HeartbeatFilter = sensor_ns.class_("HeartbeatFilter", Filter)
DeltaFilter = sensor_ns.class_("DeltaFilter", Filter)
OrFilter = sensor_ns.class_("OrFilter", Filter)
CalibrateLinearFilter = sensor_ns.class_("CalibrateLinearFilter", Filter)
RHCorrectionFilter = sensor_ns.class_("RHCorrectionFilter", Filter)
CalibratePolynomialFilter = sensor_ns.class_("CalibratePolynomialFilter", Filter)
RoundFilter = sensor_ns.class_("RoundFilter", Filter)
RoundMultipleFilter = sensor_ns.class_("RoundMultipleFilter", Filter)
RoundSignificantDigitsFilter = sensor_ns.class_("RoundSignificantDigitsFilter", Filter)

validate_unit_of_measurement = cv.All(
    cv.string_strict,
    # Keep in sync with max_data_length in api.proto
    cv.ByteLength(max=UNIT_OF_MEASUREMENT_MAX_LENGTH),
)
# Stored in an int8_t in C++, values outside -128..127 would silently wrap
validate_accuracy_decimals = cv.int_range(min=-128, max=127)
validate_icon = cv.icon
validate_device_class = cv.one_of(*DEVICE_CLASSES, lower=True, space="_")

_SENSOR_SCHEMA = (
    cv.ENTITY_BASE_SCHEMA.extend(entity_helpers.WEBSERVER_SORTING_SCHEMA)
    .extend(cv.MQTT_COMPONENT_SCHEMA)
    .extend(entity_helpers.ZIGBEE_SENSOR_SCHEMA)
    .extend(
        {
            cv.OnlyWith(CONF_MQTT_ID, "mqtt"): cv.declare_id(
                mqtt_component_class("MQTTSensorComponent")
            ),
            cv.GenerateID(): cv.declare_id(Sensor),
            cv.Optional(
                CONF_UNIT_OF_MEASUREMENT, visibility=cv.Visibility.ADVANCED
            ): validate_unit_of_measurement,
            cv.Optional(
                CONF_ACCURACY_DECIMALS, visibility=cv.Visibility.ADVANCED
            ): validate_accuracy_decimals,
            cv.Optional(
                CONF_DEVICE_CLASS, visibility=cv.Visibility.ADVANCED
            ): validate_device_class,
            cv.Optional(
                CONF_STATE_CLASS, visibility=cv.Visibility.ADVANCED
            ): validate_state_class,
            cv.Optional(
                CONF_ENTITY_CATEGORY, visibility=cv.Visibility.ADVANCED
            ): sensor_entity_category,
            cv.Optional(
                CONF_FORCE_UPDATE, default=False, visibility=cv.Visibility.ADVANCED
            ): cv.boolean,
            cv.Optional(CONF_EXPIRE_AFTER, visibility=cv.Visibility.ADVANCED): cv.All(
                cv.requires_component("mqtt"),
                cv.Any(None, cv.positive_time_period_milliseconds),
            ),
            cv.Optional(
                CONF_FILTERS, visibility=cv.Visibility.ADVANCED
            ): validate_filters,
            cv.Optional(CONF_ON_VALUE): automation.validate_automation({}),
            cv.Optional(CONF_ON_RAW_VALUE): automation.validate_automation({}),
            cv.Optional(CONF_ON_VALUE_RANGE): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ValueRangeBase),
                    cv.Optional(CONF_ABOVE): cv.templatable(cv.float_),
                    cv.Optional(CONF_BELOW): cv.templatable(cv.float_),
                },
                cv.has_at_least_one_key(CONF_ABOVE, CONF_BELOW),
            ),
        }
    )
)

_SENSOR_SCHEMA.add_extra(entity_duplicate_validator("sensor"))
_SENSOR_SCHEMA.add_extra(lazy_load_validator("zigbee", "validate_sensor"))


class SensorKind:
    """Values `sensor_schema(kind=...)` sets; unset fields are left to the caller.

    `state_class` (measurement unless the kind says otherwise) and `accuracy_decimals` are
    defaults, as sensors differ; the caller's value wins. Passing any other field the kind
    sets is an error. A plain class, not a NamedTuple, which costs more to import.
    """

    __slots__ = (
        "unit_of_measurement",
        "device_class",
        "state_class",
        "icon",
        "accuracy_decimals",
    )

    def __init__(
        self,
        unit_of_measurement: str = cv.UNDEFINED,
        device_class: str = cv.UNDEFINED,
        state_class: str = STATE_CLASS_MEASUREMENT,
        icon: str = cv.UNDEFINED,
        accuracy_decimals: int = cv.UNDEFINED,
    ) -> None:
        self.unit_of_measurement = unit_of_measurement
        self.device_class = device_class
        self.state_class = state_class
        self.icon = icon
        self.accuracy_decimals = accuracy_decimals


TEMPERATURE = SensorKind(UNIT_CELSIUS, DEVICE_CLASS_TEMPERATURE, accuracy_decimals=1)
HUMIDITY = SensorKind(UNIT_PERCENT, DEVICE_CLASS_HUMIDITY, accuracy_decimals=1)
BATTERY = SensorKind(UNIT_PERCENT, DEVICE_CLASS_BATTERY, accuracy_decimals=0)
PRESSURE = SensorKind(UNIT_HECTOPASCAL, DEVICE_CLASS_PRESSURE, accuracy_decimals=1)
ILLUMINANCE = SensorKind(UNIT_LUX, DEVICE_CLASS_ILLUMINANCE, accuracy_decimals=0)
CARBON_DIOXIDE = SensorKind(
    UNIT_PARTS_PER_MILLION, DEVICE_CLASS_CARBON_DIOXIDE, accuracy_decimals=0
)
MASS_CONCENTRATION = SensorKind(UNIT_MICROGRAMS_PER_CUBIC_METER, accuracy_decimals=0)
VOC_PPB = SensorKind(
    UNIT_PARTS_PER_BILLION,
    DEVICE_CLASS_VOLATILE_ORGANIC_COMPOUNDS_PARTS,
    icon=ICON_RADIATOR,
    accuracy_decimals=0,
)


def _particulate(device_class: str) -> SensorKind:
    return SensorKind(
        UNIT_MICROGRAMS_PER_CUBIC_METER,
        device_class,
        icon=ICON_CHEMICAL_WEAPON,
        accuracy_decimals=0,
    )


PM1 = _particulate(DEVICE_CLASS_PM1)
PM25 = _particulate(DEVICE_CLASS_PM25)
PM10 = _particulate(DEVICE_CLASS_PM10)
SIGNAL_STRENGTH = SensorKind(
    UNIT_DECIBEL_MILLIWATT, DEVICE_CLASS_SIGNAL_STRENGTH, accuracy_decimals=0
)
VOLTAGE = SensorKind(UNIT_VOLT, DEVICE_CLASS_VOLTAGE)
CURRENT = SensorKind(UNIT_AMPERE, DEVICE_CLASS_CURRENT)
FREQUENCY = SensorKind(UNIT_HERTZ, DEVICE_CLASS_FREQUENCY)
POWER = SensorKind(UNIT_WATT, DEVICE_CLASS_POWER)
POWER_KW = SensorKind(UNIT_KILOWATT, DEVICE_CLASS_POWER, accuracy_decimals=3)
APPARENT_POWER = SensorKind(UNIT_VOLT_AMPS, DEVICE_CLASS_APPARENT_POWER)
APPARENT_POWER_KVA = SensorKind(
    UNIT_KILOVOLT_AMPS, DEVICE_CLASS_APPARENT_POWER, accuracy_decimals=3
)
REACTIVE_POWER = SensorKind(UNIT_VOLT_AMPS_REACTIVE, DEVICE_CLASS_REACTIVE_POWER)
REACTIVE_POWER_KVAR = SensorKind(
    UNIT_KILOVOLT_AMPS_REACTIVE, DEVICE_CLASS_REACTIVE_POWER, accuracy_decimals=3
)
POWER_FACTOR = SensorKind(device_class=DEVICE_CLASS_POWER_FACTOR)
ENERGY_WH = SensorKind(
    UNIT_WATT_HOURS, DEVICE_CLASS_ENERGY, STATE_CLASS_TOTAL_INCREASING
)
ENERGY_KWH = SensorKind(
    UNIT_KILOWATT_HOURS,
    DEVICE_CLASS_ENERGY,
    STATE_CLASS_TOTAL_INCREASING,
    accuracy_decimals=3,
)
# No device class, matching the meters that report it today.
REACTIVE_ENERGY_KVARH = SensorKind(
    UNIT_KILOVOLT_AMPS_REACTIVE_HOURS,
    state_class=STATE_CLASS_TOTAL_INCREASING,
    accuracy_decimals=3,
)
DISTANCE_MM = SensorKind(UNIT_MILLIMETER, DEVICE_CLASS_DISTANCE, accuracy_decimals=0)
DURATION_H = SensorKind(
    UNIT_HOUR, DEVICE_CLASS_DURATION, icon=ICON_TIMER, accuracy_decimals=0
)
DURATION_MIN = SensorKind(UNIT_MINUTE, DEVICE_CLASS_DURATION, accuracy_decimals=0)
DURATION_S = SensorKind(UNIT_SECOND, DEVICE_CLASS_DURATION, accuracy_decimals=0)
# Generic quantities with no device class.
PERCENT = SensorKind(UNIT_PERCENT, accuracy_decimals=0)
ANGLE = SensorKind(UNIT_DEGREES)
LENGTH_M = SensorKind(UNIT_METER, accuracy_decimals=2)
RESISTANCE = SensorKind(UNIT_OHM, accuracy_decimals=0)
MAGNETIC_FIELD = SensorKind(UNIT_MICROTESLA, icon=ICON_MAGNET)


def _kind_value(kind: SensorKind, name: str, value: Any) -> Any:
    """The kind's value for `name`, or the caller's if the kind leaves it unset."""
    preset = getattr(kind, name)
    if preset is cv.UNDEFINED:
        return value
    if value is not cv.UNDEFINED:
        raise ValueError(f"kind already sets {name}")
    return preset


def sensor_schema(
    class_: MockObjClass = cv.UNDEFINED,
    *,
    kind: SensorKind = cv.UNDEFINED,
    unit_of_measurement: str = cv.UNDEFINED,
    icon: str = cv.UNDEFINED,
    accuracy_decimals: int = cv.UNDEFINED,
    device_class: str = cv.UNDEFINED,
    state_class: str = cv.UNDEFINED,
    entity_category: str = cv.UNDEFINED,
    filters: list = cv.UNDEFINED,
) -> cv.Schema:
    """Sensor schema; `kind` presets the unit, device class, state class, icon and decimals."""
    if kind is not cv.UNDEFINED:
        unit_of_measurement = _kind_value(
            kind, "unit_of_measurement", unit_of_measurement
        )
        device_class = _kind_value(kind, "device_class", device_class)
        icon = _kind_value(kind, "icon", icon)
        if state_class is cv.UNDEFINED:
            state_class = kind.state_class
        if accuracy_decimals is cv.UNDEFINED:
            accuracy_decimals = kind.accuracy_decimals

    schema = {}

    if class_ is not cv.UNDEFINED:
        # Not optional.
        schema[cv.GenerateID()] = cv.declare_id(class_)

    for key, default, validator in [
        (CONF_UNIT_OF_MEASUREMENT, unit_of_measurement, validate_unit_of_measurement),
        (CONF_ICON, icon, validate_icon),
        (CONF_ACCURACY_DECIMALS, accuracy_decimals, validate_accuracy_decimals),
        (CONF_DEVICE_CLASS, device_class, validate_device_class),
        (CONF_STATE_CLASS, state_class, validate_state_class),
        (CONF_ENTITY_CATEGORY, entity_category, sensor_entity_category),
        (CONF_FILTERS, filters, validate_filters),
    ]:
        if default is not cv.UNDEFINED:
            schema[cv.Optional(key, default=default)] = validator

    return _SENSOR_SCHEMA.extend(schema)


APPLY_FILTER.register(
    "offset",
    cv.templatable(cv.float_),
    automation.ApplyCall("return x + {};", ((automation.WHOLE_CONFIG, cg.float_),)),
)
APPLY_FILTER.register(
    "multiply",
    cv.templatable(cv.float_),
    automation.ApplyCall("return x * {};", ((automation.WHOLE_CONFIG, cg.float_),)),
)


TemplatableFloat = cg.esphome_ns.class_("TemplatableFn").template(cg.float_)


async def _value_list_table(values: list[Any]) -> MockObj:
    """PROGMEM value table, ended by an empty entry so filters store no count."""
    fns = [await cg.templatable(x, [], cg.float_) for x in values]
    # Identical lambdas (e.g. a YAML anchor) may keep static state, so only constants share.
    return cg.shared_progmem_array(
        "sensor_value_list",
        TemplatableFloat,
        [*fns, TemplatableFloat()],
        share=not any(isinstance(v, Lambda) for v in values),
    )


@FILTER_REGISTRY.register(
    "filter_out",
    FilterOutValueFilter,
    cv.Any(cv.templatable(cv.float_), [cv.templatable(cv.float_)]),
)
async def filter_out_filter_to_code(config: Any, filter_id: ID) -> MockObj:
    if not isinstance(config, list):
        config = [config]
    return cg.new_Pvariable(filter_id, await _value_list_table(config))


QUANTILE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_WINDOW_SIZE, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_EVERY, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_FIRST_AT, default=1): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_QUANTILE, default=0.9): cv.float_range(
                min=0, min_included=False, max=1
            ),
        }
    ),
    validate_send_first_at,
)


@FILTER_REGISTRY.register("quantile", QuantileFilter, QUANTILE_SCHEMA)
async def quantile_filter_to_code(config, filter_id):
    return cg.new_Pvariable(
        filter_id,
        config[CONF_WINDOW_SIZE],
        config[CONF_SEND_EVERY],
        config[CONF_SEND_FIRST_AT],
        config[CONF_QUANTILE],
    )


MEDIAN_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_WINDOW_SIZE, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_EVERY, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_FIRST_AT, default=1): cv.int_range(min=1, max=65535),
        }
    ),
    validate_send_first_at,
)


@FILTER_REGISTRY.register("median", MedianFilter, MEDIAN_SCHEMA)
async def median_filter_to_code(config, filter_id):
    return cg.new_Pvariable(
        filter_id,
        config[CONF_WINDOW_SIZE],
        config[CONF_SEND_EVERY],
        config[CONF_SEND_FIRST_AT],
    )


MIN_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_WINDOW_SIZE, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_EVERY, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_FIRST_AT, default=1): cv.int_range(min=1, max=65535),
        }
    ),
    validate_send_first_at,
)


@FILTER_REGISTRY.register("skip_initial", SkipInitialFilter, cv.positive_not_null_int)
async def skip_initial_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id, config)


@FILTER_REGISTRY.register("min", Filter, MIN_SCHEMA)
async def min_filter_to_code(config, filter_id):
    window_size: int = config[CONF_WINDOW_SIZE]
    send_every: int = config[CONF_SEND_EVERY]
    send_first_at: int = config[CONF_SEND_FIRST_AT]

    # Optimization: Use streaming filter for batch windows (window_size == send_every)
    # Saves 99.98% memory for large windows (e.g., 20KB → 4 bytes for window_size=5000)
    if window_size == send_every:
        # Use streaming filter - O(1) memory instead of O(n)
        rhs = StreamingMinFilter.new(window_size, send_first_at)
        return cg.Pvariable(filter_id, rhs, StreamingMinFilter)
    # Use sliding window filter - maintains ring buffer
    rhs = MinFilter.new(window_size, send_every, send_first_at)
    return cg.Pvariable(filter_id, rhs, MinFilter)


MAX_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_WINDOW_SIZE, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_EVERY, default=5): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_FIRST_AT, default=1): cv.int_range(min=1, max=65535),
        }
    ),
    validate_send_first_at,
)


@FILTER_REGISTRY.register("max", Filter, MAX_SCHEMA)
async def max_filter_to_code(config, filter_id):
    window_size: int = config[CONF_WINDOW_SIZE]
    send_every: int = config[CONF_SEND_EVERY]
    send_first_at: int = config[CONF_SEND_FIRST_AT]

    # Optimization: Use streaming filter for batch windows (window_size == send_every)
    if window_size == send_every:
        rhs = StreamingMaxFilter.new(window_size, send_first_at)
        return cg.Pvariable(filter_id, rhs, StreamingMaxFilter)
    rhs = MaxFilter.new(window_size, send_every, send_first_at)
    return cg.Pvariable(filter_id, rhs, MaxFilter)


SLIDING_AVERAGE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_WINDOW_SIZE, default=15): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_EVERY, default=15): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_FIRST_AT, default=1): cv.int_range(min=1, max=65535),
        }
    ),
    validate_send_first_at,
)


@FILTER_REGISTRY.register(
    "sliding_window_moving_average",
    Filter,
    SLIDING_AVERAGE_SCHEMA,
)
async def sliding_window_moving_average_filter_to_code(config, filter_id):
    window_size: int = config[CONF_WINDOW_SIZE]
    send_every: int = config[CONF_SEND_EVERY]
    send_first_at: int = config[CONF_SEND_FIRST_AT]

    # Optimization: Use streaming filter for batch windows (window_size == send_every)
    if window_size == send_every:
        rhs = StreamingMovingAverageFilter.new(window_size, send_first_at)
        return cg.Pvariable(filter_id, rhs, StreamingMovingAverageFilter)
    rhs = SlidingWindowMovingAverageFilter.new(window_size, send_every, send_first_at)
    return cg.Pvariable(filter_id, rhs, SlidingWindowMovingAverageFilter)


EXPONENTIAL_AVERAGE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_ALPHA, default=0.1): cv.positive_float,
            cv.Optional(CONF_SEND_EVERY, default=15): cv.int_range(min=1, max=65535),
            cv.Optional(CONF_SEND_FIRST_AT, default=1): cv.int_range(min=1, max=65535),
        }
    ),
    validate_send_first_at,
)


@FILTER_REGISTRY.register(
    "exponential_moving_average",
    ExponentialMovingAverageFilter,
    EXPONENTIAL_AVERAGE_SCHEMA,
)
async def exponential_moving_average_filter_to_code(config, filter_id):
    return cg.new_Pvariable(
        filter_id,
        config[CONF_ALPHA],
        config[CONF_SEND_EVERY],
        config[CONF_SEND_FIRST_AT],
    )


@FILTER_REGISTRY.register(
    "throttle_average",
    ThrottleAverageFilter,
    cv.time_period_range(cv.positive_time_period_milliseconds, max="24h"),
)
async def throttle_average_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id, config)


@FILTER_REGISTRY.register("lambda", ApplyFilter, cv.returning_lambda)
async def lambda_filter_to_code(config, filter_id):
    lambda_ = await cg.process_lambda(
        config, [(float, "x")], return_type=APPLY_FILTER.return_type
    )
    return APPLY_FILTER.new(filter_id, lambda_.body_lines)


def validate_delta_value(value):
    if isinstance(value, str) and value.endswith("%"):
        # Check it's a well-formed percentage, but return the string as-is
        try:
            cv.positive_float(value[:-1])
            return value
        except cv.Invalid as exc:
            raise cv.Invalid("Malformed delta % value") from exc
    return cv.positive_float(value)


# This ideally would be done with `cv.maybe_simple_value` but it doesn't seem to respect the default for min_value.
DELTA_SCHEMA = cv.Any(
    cv.All(
        {
            # Ideally this would be 'default=float("inf")' but it doesn't translate well to C++
            cv.Optional(CONF_MAX_VALUE): validate_delta_value,
            cv.Optional(CONF_MIN_VALUE, default="0.0"): validate_delta_value,
            cv.Optional(CONF_BASELINE): cv.templatable(cv.float_),
        },
        cv.has_at_least_one_key(CONF_MAX_VALUE, CONF_MIN_VALUE),
    ),
    validate_delta_value,
)


# Any plain name could be a user id that a baseline lambda reads, which this parameter would hide
DELTA_VALUE = "esphome_delta_value_"


def _delta_bound(value: float | str) -> tuple[float, bool]:
    """Return a delta bound and whether it is a fraction of the baseline."""
    if isinstance(value, str):
        return float(value[:-1]) / 100.0, True
    return value, False


@FILTER_REGISTRY.register("delta", DeltaFilter, DELTA_SCHEMA)
async def delta_filter_to_code(config: Any, filter_id: ID) -> MockObj:
    if not isinstance(config, dict):
        config = {CONF_MIN_VALUE: config}
    ref: SafeExpType = MockObj("x")
    lambda_ = None
    if (baseline := config.get(CONF_BASELINE)) is not None:
        if isinstance(baseline, Lambda):
            lambda_ = await cg.process_lambda(
                baseline, [(float, "x")], return_type=float
            )
            ref = call_lambda(lambda_)
        else:
            ref = baseline
    bounds = [_delta_bound(config[CONF_MIN_VALUE])]
    if (max_value := config.get(CONF_MAX_VALUE)) is not None:
        bounds.append(_delta_bound(max_value))
    pcts = [pct for _, pct in bounds]
    while pcts and not pcts[-1]:
        pcts.pop()
    passes = sensor_ns.delta_passes.template(*pcts) if pcts else sensor_ns.delta_passes
    call = passes(MockObj(DELTA_VALUE), ref, *(v for v, _ in bounds))
    # A baseline lambda may keep static state, so its function is never shared.
    fn = automation.apply_static_function(
        filter_id,
        bool,
        [(float, "x"), (float, DELTA_VALUE)],
        [f"return {call};"],
        share=lambda_ is None,
    )
    return cg.new_Pvariable(filter_id, fn)


@FILTER_REGISTRY.register("or", OrFilter, validate_filters)
async def or_filter_to_code(config, filter_id):
    filters = await build_filters(config)
    return cg.new_Pvariable(filter_id, cg.TemplateArguments(len(filters)), *filters)


@FILTER_REGISTRY.register(
    "throttle", ThrottleFilter, cv.positive_time_period_milliseconds
)
async def throttle_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id, config)


THROTTLE_WITH_PRIORITY_SCHEMA = cv.maybe_simple_value(
    {
        cv.Required(CONF_TIMEOUT): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_VALUE, default="nan"): cv.Any(
            cv.templatable(cv.float_), [cv.templatable(cv.float_)]
        ),
    },
    key=CONF_TIMEOUT,
)


def _is_nan_only(values: Any) -> bool:
    if not isinstance(values, list):
        values = [values]
    return bool(values) and all(isinstance(v, float) and math.isnan(v) for v in values)


@FILTER_REGISTRY.register(
    "throttle_with_priority",
    ThrottleWithPriorityFilter,
    THROTTLE_WITH_PRIORITY_SCHEMA,
)
async def throttle_with_priority_filter_to_code(
    config: ConfigType, filter_id: ID
) -> MockObj:
    values = config[CONF_VALUE]
    if not isinstance(values, list):
        values = [values]
    # Specialize the common "NaN-only" case (the schema default when the user
    # omits `value:`) to avoid the TemplatableFn<float> array + NaN lambda the
    # generic ValueListFilter path requires. Behavior is identical: NaN sensor
    # readings always bypass the throttle.
    if _is_nan_only(values):
        filter_id = filter_id.copy()
        filter_id.type = ThrottleWithPriorityNanFilter
        return cg.new_Pvariable(filter_id, config[CONF_TIMEOUT])
    table = await _value_list_table(values)
    return cg.new_Pvariable(filter_id, config[CONF_TIMEOUT], table)


HEARTBEAT_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_PERIOD): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_OPTIMISTIC, default=False): cv.boolean,
    }
)


@FILTER_REGISTRY.register(
    "heartbeat",
    HeartbeatFilter,
    cv.Any(
        cv.positive_time_period_milliseconds,
        HEARTBEAT_SCHEMA,
    ),
)
async def heartbeat_filter_to_code(config, filter_id):
    if isinstance(config, dict):
        var = cg.new_Pvariable(filter_id, config[CONF_PERIOD])
        cg.add(var.set_optimistic(config[CONF_OPTIMISTIC]))
        return var

    return cg.new_Pvariable(filter_id, config)


TIMEOUT_SCHEMA = cv.maybe_simple_value(
    {
        cv.Required(CONF_TIMEOUT): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_VALUE, default="nan"): cv.Any(
            "last", cv.templatable(cv.float_)
        ),
    },
    key=CONF_TIMEOUT,
)


@FILTER_REGISTRY.register("timeout", TimeoutFilterBase, TIMEOUT_SCHEMA)
async def timeout_filter_to_code(config, filter_id):
    filter_id = filter_id.copy()
    if config[CONF_VALUE] == "last":
        # Use TimeoutFilterLast for "last" mode (smaller, more common - LD2450, LD2412, etc.)
        filter_id.type = TimeoutFilterLast
        var = cg.new_Pvariable(filter_id, config[CONF_TIMEOUT])
    else:
        # Use TimeoutFilterConfigured for configured value mode
        filter_id.type = TimeoutFilterConfigured
        template_ = await cg.templatable(config[CONF_VALUE], [], cg.float_)
        var = cg.new_Pvariable(filter_id, config[CONF_TIMEOUT], template_)
    await cg.register_component(var, {})
    return var


@FILTER_REGISTRY.register(
    "debounce", DebounceFilter, cv.positive_time_period_milliseconds
)
async def debounce_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id, config)


CONF_DATAPOINTS = "datapoints"


def validate_calibrate_linear(config):
    datapoints = config[CONF_DATAPOINTS]
    if config[CONF_METHOD] == "exact":
        for i in range(len(datapoints) - 1):
            if datapoints[i][CONF_FROM] > datapoints[i + 1][CONF_FROM]:
                raise cv.Invalid(
                    "The 'from' values of the calibrate_linear filter must be sorted in ascending order."
                )
        for i in range(len(datapoints) - 1):
            if datapoints[i][CONF_FROM] == datapoints[i + 1][CONF_FROM]:
                raise cv.Invalid(
                    "The 'from' values of the calibrate_linear filter must not contain duplicates."
                )
    elif config[CONF_METHOD] == "least_squares" and all(
        conf[CONF_FROM] == datapoints[0][CONF_FROM] for conf in datapoints
    ):
        raise cv.Invalid(
            "The 'from' values of the calibrate_linear filter cannot all point "
            "to the same value! Please add more values to the filter."
        )
    return config


LINEAR_SEGMENT = cg.std_ns.class_("array").template(cg.float_, 3)


_LINEAR = automation.ApplyCall(
    "return x * {} + {};", (("k", cg.float_), ("b", cg.float_))
)
_LINEAR_SCHEMA = cv.Schema({cv.Required("k"): cv.float_, cv.Required("b"): cv.float_})


async def _linear_filter(filter_id: ID, k: float, b: float) -> MockObj:
    return await APPLY_FILTER.build(
        "calibrate_linear", {"k": k, "b": b}, filter_id, _LINEAR, schema=_LINEAR_SCHEMA
    )


@FILTER_REGISTRY.register(
    "calibrate_linear",
    CalibrateLinearFilter,
    cv.maybe_simple_value(
        {
            cv.Required(CONF_DATAPOINTS): cv.All(
                cv.ensure_list(validate_datapoint), cv.Length(min=2)
            ),
            cv.Optional(CONF_METHOD, default="least_squares"): cv.one_of(
                "least_squares", "exact", lower=True
            ),
        },
        validate_calibrate_linear,
        key=CONF_DATAPOINTS,
    ),
)
async def calibrate_linear_filter_to_code(config, filter_id):
    x = [conf[CONF_FROM] for conf in config[CONF_DATAPOINTS]]
    y = [conf[CONF_TO] for conf in config[CONF_DATAPOINTS]]

    if config[CONF_METHOD] == "least_squares":
        return await _linear_filter(filter_id, *fit_linear(x, y))
    linear_functions = map_linear(x, y)
    if len(linear_functions) == 1:
        # One segment needs no table
        return await _linear_filter(filter_id, *linear_functions[0][:2])
    # The last segment always has a NaN boundary, so the filter needs no count.
    table = cg.shared_progmem_array(
        "sensor_calibrate_linear", LINEAR_SEGMENT, linear_functions
    )
    return cg.new_Pvariable(filter_id, table)


CONF_DEGREE = "degree"


def validate_calibrate_polynomial(config):
    if config[CONF_DEGREE] >= len(config[CONF_DATAPOINTS]):
        raise cv.Invalid(
            f"Degree is too high! Maximum possible degree with given datapoints is {len(config[CONF_DATAPOINTS]) - 1}",
            [CONF_DEGREE],
        )
    return config


@FILTER_REGISTRY.register(
    "calibrate_polynomial",
    CalibratePolynomialFilter,
    cv.All(
        cv.Schema(
            {
                cv.Required(CONF_DATAPOINTS): cv.All(
                    cv.ensure_list(validate_datapoint), cv.Length(min=1)
                ),
                cv.Required(CONF_DEGREE): cv.positive_int,
            }
        ),
        validate_calibrate_polynomial,
    ),
)
async def calibrate_polynomial_filter_to_code(config, filter_id):
    x = [conf[CONF_FROM] for conf in config[CONF_DATAPOINTS]]
    y = [conf[CONF_TO] for conf in config[CONF_DATAPOINTS]]
    degree = config[CONF_DEGREE]
    a = [[1] + [x_ ** (i + 1) for i in range(degree)] for x_ in x]
    # Column vector
    b = [[v] for v in y]
    res = [v[0] for v in _lstsq(a, b)]
    # The first entry holds the coefficient count, so the filter needs no count field.
    table = cg.shared_progmem_array(
        "sensor_calibrate_polynomial", cg.float_, [float(len(res)), *res]
    )
    return cg.new_Pvariable(filter_id, table)


def validate_clamp(config):
    if not math.isfinite(config[CONF_MIN_VALUE]) and not math.isfinite(
        config[CONF_MAX_VALUE]
    ):
        raise cv.Invalid("Either 'min_value' or 'max_value' must be set to a number.")
    if config[CONF_MIN_VALUE] > config[CONF_MAX_VALUE]:
        raise cv.Invalid("The 'min_value' must not be larger than the 'max_value'.")
    return config


CLAMP_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_MIN_VALUE, default="NaN"): cv.float_,
            cv.Optional(CONF_MAX_VALUE, default="NaN"): cv.float_,
            cv.Optional(CONF_IGNORE_OUT_OF_RANGE, default=False): cv.boolean,
        }
    ),
    validate_clamp,
)


def _clamp_bound(config: ConfigType, value: float) -> str:
    """The bound as written, NAN for no bound.

    A literal beyond float range was infinite in the old ClampFilter, so no bound; one that
    rounds to FLT_MAX stays a bound. The compiler rounds the literal, as it always did.
    """
    try:
        bound = struct.unpack("f", struct.pack("f", value))[0]
    except OverflowError:
        return "NAN"
    return str(cg.safe_exp(value)) if math.isfinite(bound) else "NAN"


APPLY_FILTER.register(
    "clamp",
    CLAMP_SCHEMA,
    automation.ApplyCall(
        "return sensor::clamp_filter_value(x, {}, {}, {});",
        (
            (CONF_MIN_VALUE, cg.float_, _clamp_bound),
            (CONF_MAX_VALUE, cg.float_, _clamp_bound),
            (CONF_IGNORE_OUT_OF_RANGE, cg.bool_),
        ),
    ),
)


@FILTER_REGISTRY.register(
    "round",
    RoundFilter,
    cv.maybe_simple_value(
        {
            cv.Required(CONF_ACCURACY_DECIMALS): cv.uint8_t,
        },
        key=CONF_ACCURACY_DECIMALS,
    ),
)
async def round_filter_to_code(config, filter_id):
    return cg.new_Pvariable(
        filter_id,
        config[CONF_ACCURACY_DECIMALS],
    )


@FILTER_REGISTRY.register(
    "round_to_multiple_of",
    RoundMultipleFilter,
    cv.maybe_simple_value(
        {
            cv.Required(CONF_MULTIPLE): cv.positive_not_null_float,
        },
        key=CONF_MULTIPLE,
    ),
)
async def round_multiple_filter_to_code(config, filter_id):
    return cg.new_Pvariable(
        filter_id,
        config[CONF_MULTIPLE],
    )


@FILTER_REGISTRY.register(
    "round_to_significant_digits",
    RoundSignificantDigitsFilter,
    cv.int_range(min=1, max=6),
)
async def round_significant_digits_filter_to_code(config, filter_id):
    return cg.new_Pvariable(
        filter_id,
        cg.TemplateArguments(config),
    )


async def build_filters(config):
    return await cg.build_registry_list(FILTER_REGISTRY, config)


def _timeout_throttle_period(
    first: ConfigType, second: ConfigType
) -> cv.TimePeriod | None:
    """Period of a `timeout` (value `last`) directly followed by a NaN only `throttle_with_priority`."""
    timeout = first.get("timeout")
    throttle = second.get("throttle_with_priority")
    if not isinstance(timeout, dict) or not isinstance(throttle, dict):
        return None
    if timeout[CONF_VALUE] != "last" or timeout[CONF_TIMEOUT] != throttle[CONF_TIMEOUT]:
        return None
    if not _is_nan_only(throttle[CONF_VALUE]):
        return None
    return timeout[CONF_TIMEOUT]


def _timeout_throttle_merge(first: ConfigType, second: ConfigType) -> tuple | None:
    if (period := _timeout_throttle_period(first, second)) is None:
        return None
    return TimeoutThrottleFilter, [period]


class ConstChainRef(NamedTuple):
    """The address of a constant ``ConstFilterChain`` that is a sensor's whole chain."""

    ref: MockObj


async def _build_chain_filters(config: list[ConfigType]) -> list | ConstChainRef:
    """Build a sensor's filters, merging neighbours where one object does the work of several.

    Neighbouring filters without state become one function, and the radar ``timeout`` +
    ``throttle_with_priority`` pair one filter. A chain that is only one function becomes a constant.
    """
    built: list = []
    i = 0
    while i < len(config):
        if i + 1 < len(config) and (
            merged := _timeout_throttle_merge(config[i], config[i + 1])
        ):
            type_id = config[i][CONF_TYPE_ID].copy()
            type_id.type, args = merged
            var = cg.new_Pvariable(type_id, *args)
            await cg.register_component(var, {})
            built.append(var)
            i += 2
            continue
        APPLY_FILTER.capture_function(config[i][CONF_TYPE_ID])
        item = await cg.build_registry_entry(FILTER_REGISTRY, config[i])
        if (
            isinstance(item, automation.ApplyFunction)
            and built
            and isinstance(built[-1], list)
        ):
            built[-1].append(item)
        else:
            built.append([item] if isinstance(item, automation.ApplyFunction) else item)
        i += 1
    if len(built) == 1 and isinstance(built[0], list):
        return ConstChainRef(_const_filter_chain(APPLY_FILTER.fuse(built[0])))
    return [
        APPLY_FILTER.new_filter(item[0].filter_id, APPLY_FILTER.fuse(item))
        if isinstance(item, list)
        else item
        for item in built
    ]


def _const_filter_chain(fn: Any) -> MockObj:
    """The constant ``ConstFilterChain`` on ``fn``, one per function."""
    chains: dict[str, MockObj] = CORE.data.setdefault("sensor_const_filter_chains", {})
    if (chain := chains.get(str(fn))) is None:
        name = f"{fn}__const_chain"
        cg.add_global(
            cg.RawStatement(
                f"static constexpr {ConstFilterChain} {name} PROGMEM{{{fn}}};"
            )
        )
        chain = chains[str(fn)] = MockObj(f"&{name}")
    return chain


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_VALUE, "add_on_state_callback", [(float, "x")]
    ),
    automation.CallbackAutomation(
        CONF_ON_RAW_VALUE, "add_on_raw_state_callback", [(float, "x")]
    ),
)


@coroutine_with_priority(CoroPriority.AUTOMATION)
async def _build_sensor_automations(var, config):
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)
    for conf in config.get(CONF_ON_VALUE_RANGE, []):
        await automation.build_value_range_automation(conf, ValueRangeBase, var)


@setup_entity("sensor")
async def setup_sensor_core_(var, config):
    setup_device_class(config)
    setup_unit_of_measurement(config)
    cg.add_optional(var.set_state_class, config.get(CONF_STATE_CLASS))
    cg.add_optional(var.set_accuracy_decimals, config.get(CONF_ACCURACY_DECIMALS))
    # Only set force_update if True (default is False)
    if config[CONF_FORCE_UPDATE]:
        cg.add(var.set_force_update(True))
    if config.get(CONF_FILTERS):  # must exist and not be empty
        cg.add_define("USE_SENSOR_FILTER")
        filters = await _build_chain_filters(config[CONF_FILTERS])
        if isinstance(filters, ConstChainRef):
            cg.add_define("USE_SENSOR_CONST_FILTER_CHAIN")
            cg.add(var.set_const_filter_chain(filters.ref))
        else:
            for filter_ in filters:
                cg.add(var.add_filter(filter_))

    CORE.add_job(_build_sensor_automations, var, config)

    mqtt_ = await entity_helpers.setup_entity_integrations(var, config)
    if mqtt_ is not None and (
        (expire_after := config.get(CONF_EXPIRE_AFTER, cv.UNDEFINED))
        is not cv.UNDEFINED
    ):
        if expire_after is None:
            cg.add(mqtt_.disable_expire_after())
        else:
            cg.add(mqtt_.set_expire_after(expire_after))

    await lazy_load_setup("zigbee", "setup_sensor", var, config)


async def register_sensor(var, config):
    if not CORE.has_id(config[CONF_ID]):
        var = cg.Pvariable(config[CONF_ID], var)
    queue_entity_register("sensor", config)
    CORE.register_platform_component("sensor", var)
    await setup_sensor_core_(var, config)


async def new_sensor(config, *args):
    var = cg.new_Pvariable(config[CONF_ID], *args)
    await register_sensor(var, config)
    return var


def sub_sensors(
    config: ConfigType,
    *,
    parent: MockObj | ID | None = None,
    hub: MockObj | ID | None = None,
) -> SubEntities:
    """Return a SubEntities bound to new_sensor."""
    return SubEntities(new_sensor, config, parent, hub=hub, domain="sensor")


# Makes a plain sensor follow another sensor: follow_sensor(entity, source)
follow_sensor = FollowEntity("add_on_state_callback", ((cg.float_, "x"),), "x")


SENSOR_IN_RANGE_CONDITION_SCHEMA = cv.All(
    {
        cv.Required(CONF_ID): cv.use_id(Sensor),
        cv.Optional(CONF_ABOVE): cv.float_,
        cv.Optional(CONF_BELOW): cv.float_,
    },
    cv.has_at_least_one_key(CONF_ABOVE, CONF_BELOW),
)


automation.register_apply_condition(
    "sensor.in_range",
    SENSOR_IN_RANGE_CONDITION_SCHEMA,
    automation.IN_RANGE_CHECK,
    defaults=automation.IN_RANGE_DEFAULTS,
)


def validate_ntc_calibration_parameter(value):
    if isinstance(value, dict):
        return cv.Schema(
            {
                cv.Required(CONF_TEMPERATURE): cv.temperature,
                cv.Required(CONF_VALUE): cv.resistance,
            }
        )(value)

    value = cv.string(value)
    parts = value.split("->")
    if len(parts) != 2:
        raise cv.Invalid("Calibration parameter must be of form 3000 -> 23°C")
    resistance = cv.resistance(parts[0].strip())
    temperature = cv.temperature(parts[1].strip())
    return validate_ntc_calibration_parameter(
        {
            CONF_TEMPERATURE: temperature,
            CONF_VALUE: resistance,
        }
    )


CONF_A = "a"
CONF_B = "b"
CONF_C = "c"
ZERO_POINT = 273.15


def ntc_calc_steinhart_hart(value):
    r1 = value[0][CONF_VALUE]
    r2 = value[1][CONF_VALUE]
    r3 = value[2][CONF_VALUE]
    t1 = value[0][CONF_TEMPERATURE] + ZERO_POINT
    t2 = value[1][CONF_TEMPERATURE] + ZERO_POINT
    t3 = value[2][CONF_TEMPERATURE] + ZERO_POINT

    l1 = math.log(r1)
    l2 = math.log(r2)
    l3 = math.log(r3)

    y1 = 1 / t1
    y2 = 1 / t2
    y3 = 1 / t3

    g2 = (y2 - y1) / (l2 - l1)
    g3 = (y3 - y1) / (l3 - l1)

    c = (g3 - g2) / (l3 - l2) * 1 / (l1 + l2 + l3)
    b = g2 - c * (l1 * l1 + l1 * l2 + l2 * l2)
    a = y1 - (b + l1 * l1 * c) * l1
    return a, b, c


def ntc_get_abc(value):
    a = value[CONF_A]
    b = value[CONF_B]
    c = value[CONF_C]
    return a, b, c


def ntc_calc_b_constant(value):
    beta = value[CONF_B_CONSTANT]
    t0 = value[CONF_REFERENCE_TEMPERATURE] + ZERO_POINT
    r0 = value[CONF_REFERENCE_RESISTANCE]

    a = (1 / t0) - (1 / beta) * math.log(r0)
    b = 1 / beta
    c = 0
    return a, b, c


def ntc_process_calibration(value):
    if isinstance(value, dict):
        if CONF_B_CONSTANT in value:
            value = cv.Schema(
                {
                    cv.Required(CONF_B_CONSTANT): cv.All(
                        cv.float_, cv.Range(min=0, min_included=False)
                    ),
                    cv.Required(CONF_REFERENCE_TEMPERATURE): cv.All(
                        cv.temperature,
                        cv.Range(min=-ZERO_POINT, min_included=False),
                    ),
                    cv.Required(CONF_REFERENCE_RESISTANCE): cv.All(
                        cv.resistance, cv.Range(min=0, min_included=False)
                    ),
                }
            )(value)
            a, b, c = ntc_calc_b_constant(value)
        else:
            value = cv.Schema(
                {
                    cv.Required(CONF_A): cv.float_,
                    cv.Required(CONF_B): cv.float_,
                    cv.Required(CONF_C): cv.float_,
                }
            )(value)
            a, b, c = ntc_get_abc(value)
    elif isinstance(value, list):
        if len(value) != 3:
            raise cv.Invalid(
                "Steinhart–Hart Calibration must consist of exactly three values"
            )
        value = cv.Schema([validate_ntc_calibration_parameter])(value)
        a, b, c = ntc_calc_steinhart_hart(value)
    else:
        raise cv.Invalid(
            f"Calibration parameter accepts either a list for steinhart-hart calibration, or mapping for b-constant or precomputed (a, b, c) calibration, not {type(value)}"
        )
    _LOGGER.info("Coefficient: a:%s, b:%s, c:%s", a, b, c)
    return {
        CONF_A: a,
        CONF_B: b,
        CONF_C: c,
    }


_NTC_SCHEMA = cv.Schema({cv.Required(CONF_CALIBRATION): ntc_process_calibration})
_NTC_COEFFICIENTS = tuple(
    ((CONF_CALIBRATION, key), cg.double) for key in (CONF_A, CONF_B, CONF_C)
)
APPLY_FILTER.register(
    "to_ntc_resistance",
    _NTC_SCHEMA,
    automation.ApplyCall(
        "return sensor::steinhart_hart_resistance(x, {}, {}, {});",
        _NTC_COEFFICIENTS,
    ),
)
APPLY_FILTER.register(
    "to_ntc_temperature",
    _NTC_SCHEMA,
    automation.ApplyCall(
        "return sensor::steinhart_hart_temperature(x, {}, {}, {});",
        _NTC_COEFFICIENTS,
    ),
)


@FILTER_REGISTRY.register(
    "rh_correction",
    RHCorrectionFilter,
    cv.Schema(
        {
            cv.Required(CONF_TEMPERATURE_OFFSET): cv.templatable(cv.float_),
            cv.Required(CONF_SENSOR_ID): cv.use_id(Sensor),
            cv.Optional(CONF_USE_FAHRENHEIT, default=False): cv.boolean,
        }
    ),
)
async def rh_correction_filter_to_code(config: ConfigType, filter_id: ID) -> MockObj:
    sensor = await cg.get_variable(config[CONF_SENSOR_ID])
    offset = await cg.templatable(config[CONF_TEMPERATURE_OFFSET], [], cg.float_)
    return cg.new_Pvariable(filter_id, offset, sensor, config[CONF_USE_FAHRENHEIT])


def _mean(xs):
    return sum(xs) / len(xs)


def _std(x):
    return math.sqrt(sum((x_ - _mean(x)) ** 2 for x_ in x) / (len(x) - 1))


def _correlation_coeff(x, y):
    m_x, m_y = _mean(x), _mean(y)
    s_xy = sum((x_ - m_x) * (y_ - m_y) for x_, y_ in zip(x, y, strict=True))
    s_sq_x = sum((x_ - m_x) ** 2 for x_ in x)
    s_sq_y = sum((y_ - m_y) ** 2 for y_ in y)
    return s_xy / math.sqrt(s_sq_x * s_sq_y)


def fit_linear(x, y):
    assert len(x) == len(y)
    m_x, m_y = _mean(x), _mean(y)
    r = _correlation_coeff(x, y)
    k = r * (_std(y) / _std(x))
    b = m_y - k * m_x
    return k, b


def map_linear(x, y):
    assert len(x) == len(y)
    f = []
    for i in range(len(x) - 1):
        slope = (y[i + 1] - y[i]) / (x[i + 1] - x[i])
        bias = y[i] - (slope * x[i])
        next_x = x[i + 1]
        if i == len(x) - 2:
            next_x = float("NaN")
        if f and f[-1][0] == slope and f[-1][1] == bias:
            f[-1][2] = next_x
        else:
            f.append([slope, bias, next_x])
    return f


def _mat_copy(m):
    return [list(row) for row in m]


def _mat_transpose(m):
    return _mat_copy(zip(*m, strict=True))


def _mat_identity(n):
    return [[int(i == j) for j in range(n)] for i in range(n)]


def _mat_dot(a, b):
    b_t = _mat_transpose(b)
    return [
        [sum(x * y for x, y in zip(row_a, col_b, strict=True)) for col_b in b_t]
        for row_a in a
    ]


def _mat_inverse(m):
    n = len(m)
    m = _mat_copy(m)
    id = _mat_identity(n)

    for diag in range(n):
        # If diag element is 0, swap rows
        if m[diag][diag] == 0:
            for i in range(diag + 1, n):
                if m[i][diag] != 0:
                    break
            else:
                raise ValueError("Singular matrix, inverse cannot be calculated!")

            # Swap rows
            m[diag], m[i] = m[i], m[diag]
            id[diag], id[i] = id[i], id[diag]

        # Scale row to 1 in diagonal
        scaler = 1.0 / m[diag][diag]
        for j in range(n):
            m[diag][j] *= scaler
            id[diag][j] *= scaler

        # Subtract diag row
        for i in range(n):
            if i == diag:
                continue
            scaler = m[i][diag]
            for j in range(n):
                m[i][j] -= scaler * m[diag][j]
                id[i][j] -= scaler * id[diag][j]

    return id


def _lstsq(a, b):
    # min_x ||b - ax||^2_2 => x = (a^T a)^{-1} a^T b
    a_t = _mat_transpose(a)
    x = _mat_inverse(_mat_dot(a_t, a))
    return _mat_dot(_mat_dot(x, a_t), b)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(sensor_ns.using)


FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {"filter.cpp": "USE_SENSOR_FILTER"}
)
