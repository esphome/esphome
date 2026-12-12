import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_TIME_ID, ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_BECA_BHT002_ID, CONF_SWITCH_BACK_TO_SCHEDULE, BecaBHT002Climate

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BECA_BHT002_ID): cv.use_id(BecaBHT002Climate),
        cv.Required(CONF_SWITCH_BACK_TO_SCHEDULE): switch.switch_schema(
            switch.ApplySwitch,
            block_inverted=True,
            default_restore_mode="DISABLED",
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:calendar-sync",
        ),
    }
)


def _final_validate(config: ConfigType) -> None:
    climate_conf = fv.get_declaring_config(config[CONF_BECA_BHT002_ID])
    if CONF_TIME_ID not in climate_conf:
        raise cv.Invalid(f"The switch needs {CONF_TIME_ID} on the climate")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_BECA_BHT002_SWITCH")
    hub = await cg.get_variable(config[CONF_BECA_BHT002_ID])
    switches = switch.sub_switches(config, parent=hub)
    await switches(
        CONF_SWITCH_BACK_TO_SCHEDULE,
        hub.set_switch_back_to_schedule_switch,
        apply="set_switch_back_to_schedule(state)",
        publish="after",
    )
