import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["number", "select", "text_sensor"]

FIELDS = {
    "dismiss_filter": button.button_schema(
        button.ApplyButton,
        icon="mdi:bell-check-outline",
        entity_category=ENTITY_CATEGORY_CONFIG,
    ),
    "reset_filter": button.button_schema(
        button.ApplyButton,
        icon="mdi:air-filter",
        entity_category=ENTITY_CATEGORY_CONFIG,
    ),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            **{cv.Optional(key): schema for key, schema in FIELDS.items()},
        }
    ),
    cv.has_at_least_one_key(*FIELDS),
)

FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=button.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka button entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_CONTROLS")
    buttons = button.sub_buttons(config, parent=hub)
    for key in FIELDS:
        await buttons(key, None, apply=f"{key}()")
    if "dismiss_filter" in config:
        cg.add(hub.enable_filter_readback())
