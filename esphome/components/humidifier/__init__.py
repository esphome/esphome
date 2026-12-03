import math
import struct

import esphome.codegen as cg
from esphome.components.const import CONF_TARGET_HUMIDITY
import esphome.config_validation as cv
from esphome.const import CONF_DEVICE_CLASS, CONF_ID
from esphome.core import CORE, entity_helpers
from esphome.core.entity_helpers import (
    entity_duplicate_validator,
    queue_entity_register,
    setup_entity,
)

DOMAIN = "humidifier"
CODEOWNERS = ["@ChriSoftIO"]
IS_PLATFORM_COMPONENT = True
humidifier_ns = cg.esphome_ns.namespace("humidifier")
Humidifier = humidifier_ns.class_("Humidifier", cg.EntityBase)
CONF_MIN_HUMIDITY = "min_humidity"
CONF_MAX_HUMIDITY = "max_humidity"
CONF_HUMIDITY_STEP = "humidity_step"


def validate_range(config):
    low, high, step = (
        config[CONF_MIN_HUMIDITY],
        config[CONF_MAX_HUMIDITY],
        config[CONF_HUMIDITY_STEP],
    )
    if (
        not all(math.isfinite(x) for x in (low, high, step))
        or not 0 <= low < high <= 100
        or not 0 < step <= high - low
    ):
        raise cv.Invalid(
            "humidity requires 0 <= min < max <= 100 and 0 < step <= max - min"
        )
    if not all(float(x).is_integer() for x in (low, high, step)):
        raise cv.Invalid(
            "min_humidity, max_humidity and humidity_step must be integers for Home Assistant compatibility"
        )
    steps = (high - low) / step
    if not math.isfinite(steps) or struct.unpack("f", struct.pack("f", step))[0] == 0:
        raise cv.Invalid("humidity_step is too small")
    if not math.isclose(steps, round(steps), rel_tol=0, abs_tol=1e-5):
        raise cv.Invalid("humidity range must be divisible by humidity_step")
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


def validate_standalone_range(config):
    # A linked target inherits its number's range in final validation, so checking
    # the temporary defaults here would reject a valid step-only configuration.
    if CONF_TARGET_HUMIDITY in config:
        return config
    return validate_range(config)


_SCHEMA.add_extra(validate_standalone_range)


def humidifier_schema(class_):
    return _SCHEMA.extend({cv.GenerateID(): cv.declare_id(class_)})


@setup_entity(DOMAIN)
async def setup_humidifier_core_(var, config):
    entity_helpers.setup_device_class(config)
    cg.add(
        var.set_humidity_range(
            config[CONF_MIN_HUMIDITY],
            config[CONF_MAX_HUMIDITY],
            config[CONF_HUMIDITY_STEP],
        )
    )
    await entity_helpers.setup_entity_integrations(var, config)


async def new_humidifier(config):
    var = cg.new_Pvariable(config[CONF_ID])
    queue_entity_register(DOMAIN, config)
    CORE.register_platform_component(DOMAIN, var)
    await setup_humidifier_core_(var, config)
    return var


async def to_code(config):
    cg.add_global(humidifier_ns.using)
