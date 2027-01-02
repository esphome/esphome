"""Optional Madoka temperature controls and profile-based discovery."""

import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_TEMPERATURE, UNIT_CELSIUS
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN
from .climate import CONF_ADAPTIVE_SETPOINTS, DaikinMadoka

CONF_DAIKIN_MADOKA_ID = "daikin_madoka_id"
CONF_AUTO_TARGET = "auto_target"
CONF_HEAT_TARGET = "heat_target"
CONF_COOL_TARGET = "cool_target"
CONF_INITIAL_LAYOUT = "initial_layout"

_TARGETS = (CONF_AUTO_TARGET, CONF_HEAT_TARGET, CONF_COOL_TARGET)
CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            cv.Optional(CONF_INITIAL_LAYOUT): cv.one_of(
                "linked", "independent", lower=True
            ),
            **{
                cv.Optional(key): number.number_schema(
                    number.ApplyNumber,
                    device_class=DEVICE_CLASS_TEMPERATURE,
                    unit_of_measurement=UNIT_CELSIUS,
                    icon="mdi:thermostat",
                )
                for key in _TARGETS
            },
        }
    ),
    cv.has_at_least_one_key(*_TARGETS),
    cv.key_requires(CONF_AUTO_TARGET, CONF_HEAT_TARGET, CONF_COOL_TARGET),
    cv.key_requires(CONF_INITIAL_LAYOUT, CONF_AUTO_TARGET),
)


def _require_adaptive(config: ConfigType) -> ConfigType:
    # The climate platform already enforces the maximum polling interval.
    if not fv.get_declaring_config(config[CONF_DAIKIN_MADOKA_ID])[
        CONF_ADAPTIVE_SETPOINTS
    ]:
        raise cv.Invalid(
            "Madoka target controls require adaptive_setpoints: true on the climate",
            path=[CONF_DAIKIN_MADOKA_ID],
        )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    _require_adaptive,
    fv.unique_platform_key(
        domain=number.DOMAIN,
        platform=DOMAIN,
        keys=(CONF_DAIKIN_MADOKA_ID,),
        message="Group target controls for {} in one number entry",
    ),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_TARGETS")
    numbers = number.sub_numbers(config, parent=hub)
    for key in _TARGETS:
        await numbers(
            key,
            min_value=16,
            max_value=32,
            step=1,
            apply="set_target(entity, value)",
        )
    if CONF_AUTO_TARGET in config:
        cg.add_define("USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES")
        if config.get(CONF_INITIAL_LAYOUT) == "independent":
            cg.add(hub.set_initial_independent())
