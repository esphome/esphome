import esphome.codegen as cg
from esphome.components.const import CONF_MAX_HUMIDITY, CONF_MIN_HUMIDITY
import esphome.config_validation as cv
from esphome.const import CONF_DEVICE_CLASS, CONF_ID
from esphome.core import CORE, CoroPriority, coroutine_with_priority, entity_helpers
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
    low = config[CONF_MIN_HUMIDITY]
    high = config[CONF_MAX_HUMIDITY]
    step = config[CONF_HUMIDITY_STEP]
    if low >= high:
        raise cv.Invalid(
            "min_humidity must be lower than max_humidity",
            path=_range_path(path, CONF_MIN_HUMIDITY),
        )
    if step > high - low:
        raise cv.Invalid(
            "humidity_step must not exceed max_humidity - min_humidity",
            path=_range_path(path, CONF_HUMIDITY_STEP),
        )
    if (high - low) % step != 0:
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
        cv.Optional(CONF_MIN_HUMIDITY, default=0): cv.int_range(min=0, max=100),
        cv.Optional(CONF_MAX_HUMIDITY, default=100): cv.int_range(min=0, max=100),
        cv.Optional(CONF_HUMIDITY_STEP, default=1): cv.int_range(min=1, max=100),
    }
)
_SCHEMA.add_extra(entity_duplicate_validator(DOMAIN))


# Validate the completed range after linked platforms inherit their source traits.
# FINAL_VALIDATE_SCHEMA receives the whole domain list, not one entry at a time.
def final_validate(config: list[ConfigType]) -> None:
    for index, entry in enumerate(config):
        validate_range(entry, path=[index])


FINAL_VALIDATE_SCHEMA = final_validate


def humidifier_schema(class_: type[cg.MockObjClass]) -> cv.Schema:
    return _SCHEMA.extend({cv.GenerateID(): cv.declare_id(class_)})


@setup_entity(DOMAIN)
async def setup_humidifier_core_(var: cg.MockObj, config: ConfigType) -> None:
    entity_helpers.setup_device_class(config)
    humidity_range = (
        config[CONF_MIN_HUMIDITY],
        config[CONF_MAX_HUMIDITY],
        config[CONF_HUMIDITY_STEP],
    )
    # The model already defaults to 0-100 in steps of 1.
    if humidity_range != (0, 100, 1):
        cg.add(var.set_humidity_range(*humidity_range))
    await entity_helpers.setup_entity_integrations(var, config)


async def new_humidifier(config: ConfigType) -> cg.MockObj:
    var = cg.new_Pvariable(config[CONF_ID])
    queue_entity_register(DOMAIN, config)
    CORE.register_platform_component(DOMAIN, var)
    await setup_humidifier_core_(var, config)
    return var


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config: ConfigType) -> None:
    cg.add_global(humidifier_ns.using)
