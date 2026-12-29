from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import i2c, sensirion_common, sensor
from esphome.components.const import (
    CONF_HUMIDITY_SOURCE,
    CONF_NOX_INDEX,
    CONF_VOC_INDEX,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ALGORITHM_TUNING,
    CONF_COMPENSATION,
    CONF_GAIN_FACTOR,
    CONF_GATING_MAX_DURATION_MINUTES,
    CONF_ID,
    CONF_INDEX_OFFSET,
    CONF_LEARNING_TIME_GAIN_HOURS,
    CONF_LEARNING_TIME_OFFSET_HOURS,
    CONF_NOX,
    CONF_STD_INITIAL,
    CONF_STORE_BASELINE,
    CONF_TEMPERATURE_SOURCE,
    CONF_VOC,
    ICON_RADIATOR,
    STATE_CLASS_MEASUREMENT,
)
from esphome.types import ConfigType

DEPENDENCIES = ["i2c"]
AUTO_LOAD = ["sensirion_common"]
CODEOWNERS = ["@SenexCrenshaw", "@martgras"]

sgp4x_ns = cg.esphome_ns.namespace("sgp4x")
SGP4xComponent = sgp4x_ns.class_(
    "SGP4xComponent",
    sensor.Sensor,
    cg.PollingComponent,
    sensirion_common.SensirionI2CDevice,
)


def validate_sensors(config: ConfigType) -> ConfigType:
    if CONF_VOC_INDEX not in config and CONF_NOX_INDEX not in config:
        raise cv.Invalid(
            f"At least one sensor is required. Define {CONF_VOC_INDEX} and/or {CONF_NOX_INDEX}"
        )
    return config


def _gas_sensor_schema(index_offset_default: int) -> cv.Schema:
    return cv.Schema(
        {
            cv.Optional(CONF_ALGORITHM_TUNING): cv.Schema(
                {
                    cv.Optional(
                        CONF_INDEX_OFFSET, default=index_offset_default
                    ): cv.int_,
                    cv.Optional(CONF_LEARNING_TIME_OFFSET_HOURS, default=12): cv.int_,
                    cv.Optional(CONF_LEARNING_TIME_GAIN_HOURS, default=12): cv.int_,
                    cv.Optional(CONF_GATING_MAX_DURATION_MINUTES, default=720): cv.int_,
                    cv.Optional(CONF_STD_INITIAL, default=50): cv.int_,
                    cv.Optional(CONF_GAIN_FACTOR, default=230): cv.int_,
                }
            )
        }
    )


VOC_SENSOR = _gas_sensor_schema(100)
NOX_SENSOR = _gas_sensor_schema(1)

CONFIG_SCHEMA = cv.All(
    cv.rename_key(CONF_VOC, CONF_VOC_INDEX, removed_in="2027.2.0", component="sgp4x"),
    cv.rename_key(CONF_NOX, CONF_NOX_INDEX, removed_in="2027.2.0", component="sgp4x"),
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SGP4xComponent),
            cv.Optional(CONF_VOC_INDEX): sensor.sensor_schema(
                icon=ICON_RADIATOR,
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
            ).extend(VOC_SENSOR),
            cv.Optional(CONF_NOX_INDEX): sensor.sensor_schema(
                icon=ICON_RADIATOR,
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
            ).extend(NOX_SENSOR),
            cv.Optional(CONF_STORE_BASELINE, default=True): cv.boolean,
            cv.Optional(CONF_COMPENSATION): cv.Schema(
                {
                    cv.Required(CONF_HUMIDITY_SOURCE): cv.use_id(sensor.Sensor),
                    cv.Required(CONF_TEMPERATURE_SOURCE): cv.use_id(sensor.Sensor),
                },
            ),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x59)),
    validate_sensors,
)


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)

    if CONF_COMPENSATION in config:
        compensation_config = config[CONF_COMPENSATION]
        await cg.add_variable(
            var.set_humidity_sensor, compensation_config[CONF_HUMIDITY_SOURCE]
        )
        await cg.add_variable(
            var.set_temperature_sensor, compensation_config[CONF_TEMPERATURE_SOURCE]
        )

    cg.add(var.set_store_baseline(config[CONF_STORE_BASELINE]))
    if config[CONF_STORE_BASELINE]:
        cg.add_define("USE_SGP4X_PREFERENCES")

    if CONF_VOC_INDEX in config:
        sens = await sensor.new_sensor(config[CONF_VOC_INDEX])
        cg.add(var.set_voc_sensor(sens))
        if CONF_ALGORITHM_TUNING in config[CONF_VOC_INDEX]:
            cfg = config[CONF_VOC_INDEX][CONF_ALGORITHM_TUNING]
            cg.add(
                var.set_voc_algorithm_tuning(
                    cfg[CONF_INDEX_OFFSET],
                    cfg[CONF_LEARNING_TIME_OFFSET_HOURS],
                    cfg[CONF_LEARNING_TIME_GAIN_HOURS],
                    cfg[CONF_GATING_MAX_DURATION_MINUTES],
                    cfg[CONF_STD_INITIAL],
                    cfg[CONF_GAIN_FACTOR],
                )
            )

    if CONF_NOX_INDEX in config:
        sens = await sensor.new_sensor(config[CONF_NOX_INDEX])
        cg.add(var.set_nox_sensor(sens))
        if CONF_ALGORITHM_TUNING in config[CONF_NOX_INDEX]:
            cfg = config[CONF_NOX_INDEX][CONF_ALGORITHM_TUNING]
            cg.add(
                var.set_nox_algorithm_tuning(
                    cfg[CONF_INDEX_OFFSET],
                    cfg[CONF_LEARNING_TIME_OFFSET_HOURS],
                    cfg[CONF_LEARNING_TIME_GAIN_HOURS],
                    cfg[CONF_GATING_MAX_DURATION_MINUTES],
                    cfg[CONF_GAIN_FACTOR],
                )
            )
    cg.add_library(
        "Sensirion Gas Index Algorithm",
        None,
        "https://github.com/Sensirion/arduino-gas-index-algorithm.git#3.2.3",
    )


SGP4X_ACTION_SCHEMA = maybe_simple_id(
    {
        cv.Required(CONF_ID): cv.use_id(SGP4xComponent),
    }
)


for _name, _call in (
    ("sgp4x.stop_measurement", "stop_measurement()"),
    ("sgp4x.start_measurement", "start_measurement()"),
):
    automation.register_apply_action(
        _name, SGP4X_ACTION_SCHEMA, automation.ApplyCall(_call)
    )
