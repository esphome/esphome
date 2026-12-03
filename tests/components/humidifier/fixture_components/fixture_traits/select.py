import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_ID

FixtureSelect = cg.esphome_ns.namespace("fixture_traits").class_(
    "FixtureSelect", select.Select, cg.Component
)
CONFIG_SCHEMA = select.select_schema(FixtureSelect).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await select.register_select(var, config, options=["Placeholder"])
