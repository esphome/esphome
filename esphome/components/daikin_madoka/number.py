import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG, ICON_BRIGHTNESS_6
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["select", "text_sensor"]

DISPLAY_FIELDS = {
    "screen_contrast": (0x31, "mdi:contrast"),
    "screen_brightness": (0x32, ICON_BRIGHTNESS_6),
    "led_ring": (0x33, "mdi:circle-outline"),
}
FIELDS = {
    key: number.number_schema(
        number.ApplyNumber, icon=icon, entity_category=ENTITY_CATEGORY_CONFIG
    )
    for key, (_, icon) in DISPLAY_FIELDS.items()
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
    domain=number.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka number entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_CONTROLS")
    numbers = number.sub_numbers(config, parent=hub)
    for key, (tag, _) in DISPLAY_FIELDS.items():
        await numbers(
            key,
            min_value=0,
            max_value=19,
            step=1,
            apply=f"set_display_level({tag}, value)",
        )
