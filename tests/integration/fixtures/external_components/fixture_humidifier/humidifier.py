import esphome.codegen as cg
from esphome.components import humidifier
import esphome.config_validation as cv
from esphome.types import ConfigType

FixtureHumidifier = cg.esphome_ns.namespace("fixture_humidifier").class_(
    "FixtureHumidifier", cg.Component, humidifier.Humidifier
)
CONFIG_SCHEMA = humidifier.humidifier_schema(FixtureHumidifier).extend(
    cv.COMPONENT_SCHEMA
)


async def to_code(config: ConfigType) -> None:
    var = await humidifier.new_humidifier(config)
    await cg.register_component(var, config)
