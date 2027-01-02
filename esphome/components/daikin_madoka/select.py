import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import ICON_FAN
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["number", "text_sensor"]

FIELDS = {
    key: select.select_schema(select.ApplySelect, icon=ICON_FAN)
    for key in ("cooling_speed", "heating_speed")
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
    domain=select.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka select entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_CONTROLS")
    speeds = select.sub_selects(config, parent=hub)
    for key in FIELDS:
        await speeds(
            key,
            options=["Auto", "Low", "Medium", "High"],
            apply="set_fan_channel(index)",
        )
