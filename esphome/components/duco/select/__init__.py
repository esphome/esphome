import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG, CONF_ADDRESS, CONF_MODE
from esphome.types import ConfigType

from .. import (
    BOX_NODE,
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
DucoParameterSelect = duco_ns.class_("DucoParameterSelect", DucoDevice, select.Select)

CONF_BYPASS = "bypass"
CONF_ADAPTIVE_BYPASS = "adaptive_bypass"
BYPASS_OPTIONS = ["AUTO", "OPEN", "CLOSED"]
ADAPTIVE_BYPASS_OPTIONS = ["ON", "OFF"]

MODE_SCHEMA = (
    select.select_schema(DucoSelect)
    .extend({cv.Optional(CONF_ADDRESS, default=BOX_NODE): cv.int_range(1, 68)})
    .extend(cv.polling_component_schema("3s"))
)

CONFIG_SCHEMA = cv.Any(
    MODE_SCHEMA.extend(DUCO_COMPONENT_SCHEMA),
    cv.All(
        DUCO_COMPONENT_SCHEMA.extend(
            {
                cv.Optional(CONF_MODE): cv.ensure_list(MODE_SCHEMA),
                cv.Optional(CONF_BYPASS): select.select_schema(
                    DucoParameterSelect, entity_category=ENTITY_CATEGORY_CONFIG
                ).extend(cv.polling_component_schema("60s")),
                cv.Optional(CONF_ADAPTIVE_BYPASS): select.select_schema(
                    DucoParameterSelect, entity_category=ENTITY_CATEGORY_CONFIG
                ).extend(cv.polling_component_schema("60s")),
            }
        ),
        cv.has_at_least_one_key(
            CONF_MODE, CONF_BYPASS, CONF_ADAPTIVE_BYPASS
        ),
    ),
)


async def to_code(config: ConfigType) -> None:
    if (bypass_config := config.get(CONF_BYPASS)) is not None:
        var = await select.new_select(
            bypass_config, 0x10, options=BYPASS_OPTIONS, fixed_options=True
        )
        await register_duco_device(var, bypass_config, config[CONF_DUCO_ID])

    if (adaptive_config := config.get(CONF_ADAPTIVE_BYPASS)) is not None:
        var = await select.new_select(
            adaptive_config,
            0x11,
            options=ADAPTIVE_BYPASS_OPTIONS,
            fixed_options=True,
        )
        await register_duco_device(var, adaptive_config, config[CONF_DUCO_ID])

    if CONF_MODE in config:
        mode_configs = config[CONF_MODE]
    elif CONF_BYPASS not in config and CONF_ADAPTIVE_BYPASS not in config:
        mode_configs = [config]
    else:
        mode_configs = []

    for entity_config in mode_configs:
        var = await select.new_select(
            entity_config, options=DUCO_MODE_OPTIONS, fixed_options=True
        )
        cg.add(var.set_address(entity_config[CONF_ADDRESS]))
        await register_duco_device(var, entity_config, config[CONF_DUCO_ID])
