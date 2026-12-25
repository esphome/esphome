from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import i2c, sensirion_common, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_PM_1_0,
    CONF_PM_2_5,
    CONF_PM_4_0,
    CONF_PM_10_0,
    CONF_PM_SIZE,
    CONF_PMC_0_5,
    CONF_PMC_1_0,
    CONF_PMC_2_5,
    CONF_PMC_4_0,
    CONF_PMC_10_0,
    ICON_CHEMICAL_WEAPON,
    ICON_COUNTER,
    ICON_RULER,
    STATE_CLASS_MEASUREMENT,
    UNIT_COUNTS_PER_CUBIC_CENTIMETER,
    UNIT_MICROMETER,
)
from esphome.types import ConfigType

CODEOWNERS = ["@martgras"]
DEPENDENCIES = ["i2c"]
AUTO_LOAD = ["sensirion_common"]

sps30_ns = cg.esphome_ns.namespace("sps30")
SPS30Component = sps30_ns.class_(
    "SPS30Component", cg.PollingComponent, sensirion_common.SensirionI2CDevice
)

CONF_AUTO_CLEANING_INTERVAL = "auto_cleaning_interval"
CONF_IDLE_INTERVAL = "idle_interval"


def auto_cleaning_interval(value):
    """Validate the auto cleaning interval, in whole seconds.

    `never` (or 0s) sets the interval to 0, which disables auto cleaning.
    """
    if isinstance(value, str) and value.lower() == "never":
        return cv.TimePeriodSeconds(seconds=0)
    return cv.positive_time_period_seconds(value)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SPS30Component),
            cv.Optional(CONF_PM_1_0): sensor.sensor_schema(
                kind=sensor.PM1, accuracy_decimals=2
            ),
            cv.Optional(CONF_PM_2_5): sensor.sensor_schema(
                kind=sensor.PM25, accuracy_decimals=2
            ),
            cv.Optional(CONF_PM_4_0): sensor.sensor_schema(
                kind=sensor.MASS_CONCENTRATION,
                icon=ICON_CHEMICAL_WEAPON,
                accuracy_decimals=2,
            ),
            cv.Optional(CONF_PM_10_0): sensor.sensor_schema(
                kind=sensor.PM10, accuracy_decimals=2
            ),
            cv.Optional(CONF_PMC_0_5): sensor.sensor_schema(
                unit_of_measurement=UNIT_COUNTS_PER_CUBIC_CENTIMETER,
                icon=ICON_COUNTER,
                accuracy_decimals=2,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_PMC_1_0): sensor.sensor_schema(
                unit_of_measurement=UNIT_COUNTS_PER_CUBIC_CENTIMETER,
                icon=ICON_COUNTER,
                accuracy_decimals=2,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_PMC_2_5): sensor.sensor_schema(
                unit_of_measurement=UNIT_COUNTS_PER_CUBIC_CENTIMETER,
                icon=ICON_COUNTER,
                accuracy_decimals=2,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_PMC_4_0): sensor.sensor_schema(
                unit_of_measurement=UNIT_COUNTS_PER_CUBIC_CENTIMETER,
                icon=ICON_COUNTER,
                accuracy_decimals=2,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_PMC_10_0): sensor.sensor_schema(
                unit_of_measurement=UNIT_COUNTS_PER_CUBIC_CENTIMETER,
                icon=ICON_COUNTER,
                accuracy_decimals=2,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_PM_SIZE): sensor.sensor_schema(
                unit_of_measurement=UNIT_MICROMETER,
                icon=ICON_RULER,
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_AUTO_CLEANING_INTERVAL): auto_cleaning_interval,
            cv.Optional(CONF_IDLE_INTERVAL): cv.update_interval,
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x69))
)


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)

    await sensor.sub_sensors(config, hub=var).each(
        CONF_PM_1_0,
        CONF_PM_2_5,
        CONF_PM_4_0,
        CONF_PM_10_0,
        CONF_PMC_0_5,
        CONF_PMC_1_0,
        CONF_PMC_2_5,
        CONF_PMC_4_0,
        CONF_PMC_10_0,
        CONF_PM_SIZE,
    )

    if (interval := config.get(CONF_AUTO_CLEANING_INTERVAL)) is not None:
        cg.add(var.set_auto_cleaning_interval(interval.total_seconds))

    cg.add_optional(var.set_idle_interval, config.get(CONF_IDLE_INTERVAL))


SPS30_ACTION_SCHEMA = maybe_simple_id(
    {
        cv.Required(CONF_ID): cv.use_id(SPS30Component),
    }
)


for _name, _call in (
    ("sps30.start_fan_autoclean", "start_fan_cleaning()"),
    ("sps30.start_measurement", "start_measurement()"),
    ("sps30.stop_measurement", "stop_measurement()"),
):
    automation.register_apply_action(
        _name, SPS30_ACTION_SCHEMA, automation.ApplyCall(_call)
    )
