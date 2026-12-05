import math
from typing import cast

import esphome.codegen as cg
from esphome.components.const import CONF_MAX_HUMIDITY, CONF_MIN_HUMIDITY
import esphome.config_validation as cv
from esphome.const import CONF_DEVICE_CLASS, CONF_ID
from esphome.core import CORE, entity_helpers
from esphome.core.entity_helpers import (
    entity_duplicate_validator,
    queue_entity_register,
    setup_entity,
)
from esphome.types import ConfigType

DOMAIN = "humidifier"
CODEOWNERS = ["@ChriSoftIO"]
IS_PLATFORM_COMPONENT = True
humidifier_ns = cg.esphome_ns.namespace("humidifier")
Humidifier = humidifier_ns.class_("Humidifier", cg.EntityBase)
CONF_HUMIDITY_STEP = "humidity_step"


def _range_path(path: list[int | str] | None, key: str) -> list[int | str]:
    return [*(path or []), key]


def validate_range(
    config: ConfigType, path: list[int | str] | None = None
) -> ConfigType:
    low, high, step = (
        float(cast(float, config[CONF_MIN_HUMIDITY])),
        float(cast(float, config[CONF_MAX_HUMIDITY])),
        float(cast(float, config[CONF_HUMIDITY_STEP])),
    )
    if not math.isfinite(low):
        raise cv.Invalid(
            "min_humidity must be a finite number",
            path=_range_path(path, CONF_MIN_HUMIDITY),
        )
    if not math.isfinite(high):
        raise cv.Invalid(
            "max_humidity must be a finite number",
            path=_range_path(path, CONF_MAX_HUMIDITY),
        )
    if not math.isfinite(step):
        raise cv.Invalid(
            "humidity_step must be a finite number",
            path=_range_path(path, CONF_HUMIDITY_STEP),
        )
    if low < 0:
        raise cv.Invalid(
            "min_humidity must be at least 0", path=_range_path(path, CONF_MIN_HUMIDITY)
        )
    if high > 100:
        raise cv.Invalid(
            "max_humidity must be at most 100",
            path=_range_path(path, CONF_MAX_HUMIDITY),
        )
    if low >= high:
        raise cv.Invalid(
            "min_humidity must be lower than max_humidity",
            path=_range_path(path, CONF_MIN_HUMIDITY),
        )
    if step <= 0:
        raise cv.Invalid(
            "humidity_step must be greater than 0",
            path=_range_path(path, CONF_HUMIDITY_STEP),
        )
    if step > high - low:
        raise cv.Invalid(
            "humidity_step must not exceed max_humidity - min_humidity",
            path=_range_path(path, CONF_HUMIDITY_STEP),
        )
    for key, value in (
        (CONF_MIN_HUMIDITY, low),
        (CONF_MAX_HUMIDITY, high),
        (CONF_HUMIDITY_STEP, step),
    ):
        if not float(value).is_integer():
            raise cv.Invalid(
                f"{key} must be an integer for Home Assistant compatibility",
                path=_range_path(path, key),
            )
    steps = (high - low) / step
    if not math.isclose(steps, round(steps), rel_tol=0, abs_tol=1e-5):
        raise cv.Invalid(
            "max_humidity - min_humidity must be divisible by humidity_step",
            path=_range_path(path, CONF_HUMIDITY_STEP),
        )
    return config


_SCHEMA = cv.ENTITY_BASE_SCHEMA.extend(
    {
        cv.Optional(CONF_DEVICE_CLASS): cv.one_of(
            "humidifier", "dehumidifier", lower=True
        ),
        cv.Optional(CONF_MIN_HUMIDITY, default=0): cv.float_,
        cv.Optional(CONF_MAX_HUMIDITY, default=100): cv.float_,
        cv.Optional(CONF_HUMIDITY_STEP, default=1): cv.float_,
    }
)
_SCHEMA.add_extra(entity_duplicate_validator(DOMAIN))


# Validate the completed range after linked platforms inherit their source traits.
# FINAL_VALIDATE_SCHEMA receives the whole domain list, not one entry at a time.
def final_validate(config: list[ConfigType]) -> list[ConfigType]:
    for index, entry in enumerate(config):
        validate_range(entry, path=[index])
    return config


FINAL_VALIDATE_SCHEMA = final_validate


def humidifier_schema(class_: type[cg.MockObjClass]) -> cv.Schema:
    return _SCHEMA.extend({cv.GenerateID(): cv.declare_id(class_)})


@setup_entity(DOMAIN)
async def setup_humidifier_core_(var: cg.MockObj, config: ConfigType) -> None:
    entity_helpers.setup_device_class(config)
    cg.add(
        var.set_humidity_range(
            config[CONF_MIN_HUMIDITY],
            config[CONF_MAX_HUMIDITY],
            config[CONF_HUMIDITY_STEP],
        )
    )
    await entity_helpers.setup_entity_integrations(var, config)


async def new_humidifier(config: ConfigType) -> cg.MockObj:
    var = cg.new_Pvariable(config[CONF_ID])
    queue_entity_register(DOMAIN, config)
    CORE.register_platform_component(DOMAIN, var)
    await setup_humidifier_core_(var, config)
    return var


async def to_code(config: ConfigType) -> None:
    cg.add_global(humidifier_ns.using)
