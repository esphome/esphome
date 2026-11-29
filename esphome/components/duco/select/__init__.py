from esphome.components import select
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from .. import (
    CONF_DUCO_ID,
    DUCO_COMPONENT_SCHEMA,
    DucoDevice,
    duco_ns,
    register_duco_device,
)

DEPENDENCIES = ["duco"]
CODEOWNERS = ["@kokx", "@w1ll14m"]

# Same order as MODE_CODES in select.cpp
DUCO_MODE_OPTIONS = [
    "AUTO",
    "MAN1",
    "MAN2",
    "MAN3",
    "EMPT",
    "CNT1",
    "CNT2",
    "CNT3",
    "MAN1x2",
    "MAN2x2",
    "MAN3x2",
    "MAN1x3",
    "MAN2x3",
    "MAN3x3",
]

DucoSelect = duco_ns.class_("DucoSelect", DucoDevice, select.Select)
DucoBypassControl = duco_ns.class_("DucoBypassControl", DucoDevice, select.Select)
DucoAdaptiveBypassControl = duco_ns.class_(
    "DucoAdaptiveBypassControl", DucoDevice, select.Select
)

CONF_BYPASS = "bypass"
CONF_ADAPTIVE_BYPASS = "adaptive_bypass"
BYPASS_OPTIONS = ["AUTO", "OPEN", "CLOSED"]
ADAPTIVE_BYPASS_OPTIONS = ["ON", "OFF"]

MODE_SCHEMA = select.select_schema(DucoSelect).extend(cv.polling_component_schema("3s"))

CONFIG_SCHEMA = cv.Any(
    MODE_SCHEMA.extend(DUCO_COMPONENT_SCHEMA),
    cv.All(
        DUCO_COMPONENT_SCHEMA.extend(
            {
                cv.Optional(CONF_BYPASS): select.select_schema(
                    DucoBypassControl, entity_category=ENTITY_CATEGORY_CONFIG
                ).extend(cv.polling_component_schema("60s")),
                cv.Optional(CONF_ADAPTIVE_BYPASS): select.select_schema(
                    DucoAdaptiveBypassControl, entity_category=ENTITY_CATEGORY_CONFIG
                ).extend(cv.polling_component_schema("60s")),
            }
        ),
        cv.has_at_least_one_key(CONF_BYPASS, CONF_ADAPTIVE_BYPASS),
    ),
)


async def to_code(config: ConfigType) -> None:
    if (bypass_config := config.get(CONF_BYPASS)) is not None:
        var = await select.new_select(
            bypass_config, options=BYPASS_OPTIONS, fixed_options=True
        )
        await register_duco_device(var, bypass_config, config[CONF_DUCO_ID])
    if (adaptive_config := config.get(CONF_ADAPTIVE_BYPASS)) is not None:
        var = await select.new_select(
            adaptive_config, options=ADAPTIVE_BYPASS_OPTIONS, fixed_options=True
        )
        await register_duco_device(var, adaptive_config, config[CONF_DUCO_ID])
    if CONF_BYPASS not in config and CONF_ADAPTIVE_BYPASS not in config:
        var = await select.new_select(
            config, options=DUCO_MODE_OPTIONS, fixed_options=True
        )
        await register_duco_device(var, config, config[CONF_DUCO_ID])
