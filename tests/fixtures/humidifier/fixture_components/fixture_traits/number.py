import esphome.codegen as cg
from esphome.components import number
from esphome.const import CONF_ID

FixtureNumber = cg.esphome_ns.namespace("fixture_traits").class_(
    "FixtureNumber", number.Number, cg.Component
)
CONFIG_SCHEMA = number.number_schema(FixtureNumber).extend(
    __import__(
        "esphome.config_validation", fromlist=["COMPONENT_SCHEMA"]
    ).COMPONENT_SCHEMA
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await number.register_number(var, config, min_value=0, max_value=100, step=1)
