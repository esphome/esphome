import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_NOISE_FLOOR, CONF_SAMPLE_INTERVAL
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_UPDATE_INTERVAL,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    ENTITY_CATEGORY_DIAGNOSTIC,
    SCHEDULER_DONT_RUN,
    STATE_CLASS_MEASUREMENT,
    UNIT_DECIBEL_MILLIWATT,
)
from esphome.types import ConfigType

from .. import CONF_SX127X_ID, SX127x, sx127x_ns

DEPENDENCIES = ["sx127x"]

# Samples kept for one update; each is two bytes
MAX_SAMPLES = 1000

SX127xSensor = sx127x_ns.class_(
    "SX127xSensor", cg.PollingComponent, cg.Parented.template(SX127x)
)


def _intervals(config: ConfigType) -> int:
    return (
        config[CONF_UPDATE_INTERVAL].total_milliseconds
        // config[CONF_SAMPLE_INTERVAL].total_milliseconds
    )


def _fits_buffer(config: ConfigType) -> ConfigType:
    if config[CONF_UPDATE_INTERVAL].total_milliseconds == SCHEDULER_DONT_RUN:
        raise cv.Invalid(
            f"'{CONF_UPDATE_INTERVAL}: never' is not supported; the noise floor is "
            "published at each update"
        )
    if _intervals(config) > MAX_SAMPLES:
        raise cv.Invalid(
            f"At most {MAX_SAMPLES} samples are taken in each update interval; "
            f"lengthen '{CONF_SAMPLE_INTERVAL}' or shorten '{CONF_UPDATE_INTERVAL}'"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SX127xSensor),
            cv.GenerateID(CONF_SX127X_ID): cv.use_id(SX127x),
            # Sampled from loop(), so not more often than the main loop runs
            cv.Optional(CONF_SAMPLE_INTERVAL, default="100ms"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(milliseconds=20)),
            ),
            cv.Required(CONF_NOISE_FLOOR): sensor.sensor_schema(
                unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    ).extend(cv.polling_component_schema("10s")),
    _fits_buffer,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(
        config[CONF_ID],
        await sensor.new_sensor(config[CONF_NOISE_FLOOR]),
        config[CONF_SAMPLE_INTERVAL].total_milliseconds,
    )
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_SX127X_ID])
    count = min(MAX_SAMPLES, _intervals(config) + 1)
    cg.add(var.set_sample_storage(cg.static_storage(config[CONF_ID], cg.int16, count)))
