import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
import esphome.final_validate as fv

from .climate import CONF_VMC_MODE, DaikinMadoka, daikin_madoka_ns

CODEOWNERS = ["@itestoni"]

VentilationModeSelect = daikin_madoka_ns.class_(
    "VentilationModeSelect", select.Select, cg.Component
)

CONF_DAIKIN_MADOKA_ID = "daikin_madoka_id"

VENTILATION_MODES = ["Auto", "Heat recovery", "Bypass"]

CONFIG_SCHEMA = (
    select.select_schema(VentilationModeSelect)
    .extend(cv.COMPONENT_SCHEMA)
    .extend(
        {
            cv.Required(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
        }
    )
)


def _final_validate(config):
    climate_config = fv.get_declaring_config(config[CONF_DAIKIN_MADOKA_ID])
    if not climate_config.get(CONF_VMC_MODE, False):
        raise cv.Invalid(
            "daikin_madoka select requires the referenced climate to have 'vmc_mode: true'",
            path=[CONF_DAIKIN_MADOKA_ID],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = await select.new_select(config, options=VENTILATION_MODES)
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add(var.set_parent(parent))
