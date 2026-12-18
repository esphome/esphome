from esphome import automation
import esphome.codegen as cg
from esphome.components import sensor, time
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACCURACY_DECIMALS,
    CONF_DEVICE_CLASS,
    CONF_ICON,
    CONF_ID,
    CONF_INTERVAL,
    CONF_PERIOD,
    CONF_REPORT,
    CONF_RESTORE,
    CONF_SENSOR_ID,
    CONF_STATE_CLASS,
    CONF_TIME_ID,
    CONF_UNIT_OF_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
)
from esphome.core.entity_helpers import inherit_property_from
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

period_delta_ns = cg.esphome_ns.namespace("period_delta")
PeriodDeltaSensor = period_delta_ns.class_(
    "PeriodDeltaSensor", sensor.Sensor, cg.Component
)

PeriodDeltaPeriod = period_delta_ns.enum("PeriodDeltaPeriod")
PERIODS: dict[str, cg.MockObj] = PeriodDeltaPeriod.options(
    "hourly", "daily", "weekly", "monthly", "yearly", prefix="PERIOD_DELTA_PERIOD_"
)
PeriodDeltaReport = period_delta_ns.enum("PeriodDeltaReport")
REPORTS: dict[str, cg.MockObj] = PeriodDeltaReport.options(
    "current", "previous", prefix="PERIOD_DELTA_REPORT_"
)

BASE_SCHEMA: cv.Schema = (
    sensor.sensor_schema(PeriodDeltaSensor)
    .extend(
        {
            cv.Required(CONF_SENSOR_ID): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_REPORT, default="current"): cv.enum(REPORTS, lower=True),
            cv.Optional(CONF_RESTORE, default=True): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)

PERIOD_SCHEMA: cv.Schema = BASE_SCHEMA.extend(
    {
        cv.GenerateID(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Required(CONF_PERIOD): cv.enum(PERIODS, lower=True),
    }
)

# The C++ side holds the interval in 32 bits, and 2^32 - 1 ms means a timer that never runs.
_INTERVAL = cv.All(
    cv.positive_time_period_milliseconds,
    cv.Range(min=cv.TimePeriod(seconds=1), max=cv.TimePeriod(milliseconds=2**32 - 2)),
)

INTERVAL_SCHEMA: cv.Schema = BASE_SCHEMA.extend(
    {
        cv.Required(CONF_INTERVAL): _INTERVAL,
    }
)


@schema_extractor("schema")
def _validate_schema(config: ConfigType) -> ConfigType:
    if config is SCHEMA_EXTRACT:
        return BASE_SCHEMA.extend(
            {
                cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
                cv.Optional(CONF_PERIOD): cv.enum(PERIODS, lower=True),
                cv.Optional(CONF_INTERVAL): _INTERVAL,
            }
        )
    # Only calendar periods need a clock, so the time id is generated for them alone.
    if CONF_INTERVAL in config:
        return INTERVAL_SCHEMA(config)
    return PERIOD_SCHEMA(config)


def _default_state_class(config: ConfigType) -> ConfigType:
    # The running value falls back to 0 at each boundary, which a total_increasing sensor treats as a reset.
    # The previous period's total goes up and down, so it gets no state class.
    if CONF_STATE_CLASS not in config and config[CONF_REPORT] == "current":
        config[CONF_STATE_CLASS] = sensor.validate_state_class(
            STATE_CLASS_TOTAL_INCREASING
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.has_exactly_one_key(CONF_PERIOD, CONF_INTERVAL),
    _validate_schema,
    _default_state_class,
)

FINAL_VALIDATE_SCHEMA = cv.All(
    inherit_property_from(CONF_ICON, CONF_SENSOR_ID),
    inherit_property_from(CONF_UNIT_OF_MEASUREMENT, CONF_SENSOR_ID),
    inherit_property_from(CONF_ACCURACY_DECIMALS, CONF_SENSOR_ID),
    inherit_property_from(CONF_DEVICE_CLASS, CONF_SENSOR_ID),
)


async def to_code(config: ConfigType) -> None:
    source = await cg.get_variable(config[CONF_SENSOR_ID])
    var = cg.new_Pvariable(config[CONF_ID], source)
    await cg.register_component(var, config)
    await sensor.register_sensor(var, config)

    if (period := config.get(CONF_PERIOD)) is not None:
        clock = await cg.get_variable(config[CONF_TIME_ID])
        cg.add(var.set_period(clock, period))
    else:
        cg.add(var.set_fixed_interval(config[CONF_INTERVAL]))
    cg.add(var.set_report(config[CONF_REPORT]))
    cg.add(var.set_restore(config[CONF_RESTORE]))
    if config[CONF_RESTORE]:
        cg.add_define("USE_PERIOD_DELTA_PREFERENCES")


automation.register_apply_action(
    "sensor.period_delta.reset",
    automation.maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(PeriodDeltaSensor),
        }
    ),
    automation.ApplyCall("reset()"),
)
