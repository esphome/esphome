import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import (
    CONF_NOISE_FLOOR,
    CONF_PREAMBLE_DETECT,
    CONF_SAMPLE_INTERVAL,
)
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
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import CONF_LR2021_ID, CONF_MODULATION, CONF_SYNC_VALUE, LR2021, lr2021_ns

DEPENDENCIES = ["lr2021"]

# Samples kept for one update; each is two bytes
MAX_SAMPLES = 1000

LR2021Sensor = lr2021_ns.class_(
    "LR2021Sensor", cg.PollingComponent, cg.Parented.template(LR2021)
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
            cv.GenerateID(): cv.declare_id(LR2021Sensor),
            cv.GenerateID(CONF_LR2021_ID): cv.use_id(LR2021),
            # Sampled from loop(), so not more often than the main loop runs
            cv.Optional(CONF_SAMPLE_INTERVAL, default="100ms"): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="20ms"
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


def _final_validate(config: ConfigType) -> ConfigType:
    radio = fv.get_declaring_config(config[CONF_LR2021_ID])
    if radio[CONF_MODULATION] != "LORA" and not radio[CONF_SYNC_VALUE]:
        raise cv.Invalid(
            f"Without LoRa modulation the radio needs a '{CONF_SYNC_VALUE}', so that the sensor can tell when a "
            "packet is arriving and not count its power as noise",
            path=[CONF_LR2021_ID],
        )
    if radio[CONF_MODULATION] != "LORA" and radio[CONF_PREAMBLE_DETECT] == 0:
        raise cv.Invalid(
            f"Without LoRa modulation the radio needs a nonzero '{CONF_PREAMBLE_DETECT}', so that the sensor "
            "does not count a packet's preamble as noise",
            path=[CONF_LR2021_ID],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(
        config[CONF_ID],
        await sensor.new_sensor(config[CONF_NOISE_FLOOR]),
        config[CONF_SAMPLE_INTERVAL].total_milliseconds,
    )
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_LR2021_ID])
    count = min(MAX_SAMPLES, _intervals(config) + 1)
    cg.add(var.set_sample_storage(cg.static_storage(config[CONF_ID], cg.int16, count)))
