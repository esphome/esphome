"""Indoor operating hours reported by a Madoka climate controller."""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC, STATE_CLASS_TOTAL_INCREASING
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]

CONF_DAIKIN_MADOKA_ID = "daikin_madoka_id"
CONF_REQUEST_OPERATING_HOURS = "request_operating_hours"
CONF_HOURS_START_DELAY = "hours_start_delay"
_HOUR_KEYS = ("indoor_hours", "fan_hours", "power_hours")
_HOUR_SCHEMA = sensor.sensor_schema(
    kind=sensor.DURATION_H,
    state_class=STATE_CLASS_TOTAL_INCREASING,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)


def _validate_delay(config: ConfigType) -> ConfigType:
    if CONF_HOURS_START_DELAY in config and not config[CONF_REQUEST_OPERATING_HOURS]:
        raise cv.Invalid(
            "hours_start_delay requires request_operating_hours: true",
            path=[CONF_HOURS_START_DELAY],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            cv.Optional(CONF_REQUEST_OPERATING_HOURS, default=False): cv.boolean,
            cv.Optional(CONF_HOURS_START_DELAY): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="1ms", max="5min"
            ),
            **{cv.Optional(key): _HOUR_SCHEMA for key in _HOUR_KEYS},
        }
    ),
    cv.has_at_least_one_key(*_HOUR_KEYS),
    _validate_delay,
)

FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=sensor.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Only one daikin_madoka sensor entry is allowed per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_HOURS")
    await sensor.sub_sensors(config, hub=hub).each(*_HOUR_KEYS)
    if config[CONF_REQUEST_OPERATING_HOURS]:
        cg.add(hub.enable_hour_request())
        if (delay := config.get(CONF_HOURS_START_DELAY)) is not None:
            cg.add(hub.set_hours_start_delay(delay.total_milliseconds))
