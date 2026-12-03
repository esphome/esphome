import esphome.codegen as cg
from esphome.components import binary_sensor, humidifier, number, select, sensor, switch
from esphome.components.const import CONF_TARGET_HUMIDITY
import esphome.config_validation as cv
from esphome.const import CONF_ACTIVE, CONF_MODE, CONF_POWER
import esphome.final_validate as fv

from .. import template_ns

TemplateHumidifier = template_ns.class_(
    "TemplateHumidifier", cg.Component, humidifier.Humidifier
)
CONF_MODES = "modes"
CONF_CURRENT_HUMIDITY = "current_humidity"


def validate_modes(value):
    if any(not mode for mode in value) or len(value) != len(set(value)):
        raise cv.Invalid("modes must be non-empty and unique")
    return value


def validate_links(config):
    if CONF_POWER not in config and any(
        k in config
        for k in (CONF_CURRENT_HUMIDITY, CONF_TARGET_HUMIDITY, CONF_MODE, CONF_ACTIVE)
    ):
        raise cv.Invalid("linked entities require power")
    if CONF_POWER in config and CONF_TARGET_HUMIDITY not in config:
        raise cv.Invalid("linked humidifier requires target_humidity")
    if CONF_POWER in config and config[CONF_MODES] and CONF_MODE not in config:
        raise cv.Invalid("linked modes require a select")
    return config


_RANGE_KEYS = (
    humidifier.CONF_MIN_HUMIDITY,
    humidifier.CONF_MAX_HUMIDITY,
    humidifier.CONF_HUMIDITY_STEP,
)
_EXPLICIT = "_linked_explicit_range"


def remember_explicit(config):
    config = config.copy()
    config[_EXPLICIT] = [key for key in (*_RANGE_KEYS, CONF_MODES) if key in config]
    return config


def final_validate(config):
    explicit = config.pop(_EXPLICIT, [])
    if CONF_POWER in config:
        source = fv.get_declaring_config(config[CONF_TARGET_HUMIDITY])
        source_keys = ("min_value", "max_value", "step")
        for key, source_key in zip(_RANGE_KEYS, source_keys, strict=False):
            if source_key not in source:
                if key not in explicit:
                    raise cv.Invalid(
                        f"{key} must be explicit when linked number {source_key} is not declared in YAML"
                    )
            else:
                if key in explicit and config[key] != source[source_key]:
                    raise cv.Invalid(f"{key} conflicts with linked number {source_key}")
                config[key] = source[source_key]
    humidifier.validate_range(config)
    if CONF_MODE in config:
        options = fv.get_declaring_config(config[CONF_MODE]).get("options")
        if options is None:
            if CONF_MODES not in explicit or not config[CONF_MODES]:
                raise cv.Invalid(
                    "modes must be explicit when linked select options are not declared in YAML"
                )
        else:
            if isinstance(options, dict):
                options = list(options.values())
            options = cv.ensure_list(cv.string_strict)(options)
            validate_modes(options)
            if CONF_MODES in explicit and config[CONF_MODES] != options:
                raise cv.Invalid("modes conflict with linked select options")
            config[CONF_MODES] = options
    return config


FINAL_VALIDATE_SCHEMA = final_validate


CONFIG_SCHEMA = cv.All(
    remember_explicit,
    humidifier.humidifier_schema(TemplateHumidifier)
    .extend(
        {
            cv.Optional(_EXPLICIT): cv.ensure_list(cv.string),
            cv.Optional(CONF_MODES, default=[]): cv.All(
                cv.ensure_list(cv.string_strict), validate_modes
            ),
            cv.Optional(CONF_POWER): cv.use_id(switch.Switch),
            cv.Optional(CONF_CURRENT_HUMIDITY): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_TARGET_HUMIDITY): cv.use_id(number.Number),
            cv.Optional(CONF_MODE): cv.use_id(select.Select),
            cv.Optional(CONF_ACTIVE): cv.use_id(binary_sensor.BinarySensor),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    validate_links,
)


async def to_code(config):
    var = await humidifier.new_humidifier(config)
    await cg.register_component(var, config)
    cg.add(var.set_modes(config[CONF_MODES]))
    for key in (
        CONF_POWER,
        CONF_CURRENT_HUMIDITY,
        CONF_TARGET_HUMIDITY,
        CONF_MODE,
        CONF_ACTIVE,
    ):
        if key in config:
            entity = await cg.get_variable(config[key])
            setter = {
                CONF_CURRENT_HUMIDITY: "set_current_humidity_sensor",
                CONF_ACTIVE: "set_active_binary_sensor",
            }.get(key, f"set_{key}")
            cg.add(getattr(var, setter)(entity))
